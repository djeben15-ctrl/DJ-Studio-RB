#pragma once
#include "SmartSetCore.h"
#include <memory>
#include <atomic>

class SmartSetPanel final : public juce::Component
{
    using Hit=rbsmart::Hit;
    struct Rows final:juce::ListBoxModel
    {
        SmartSetPanel& owner; bool isSet;
        Rows(SmartSetPanel& p,bool s):owner(p),isSet(s){}
        int getNumRows()override{return static_cast<int>(isSet?owner.sequence.size():owner.suggestions.size());}
        void paintListBoxItem(int row,juce::Graphics& g,int w,int h,bool selected)override
        {owner.drawRow(isSet,row,g,w,h,selected);}
        void listBoxItemDoubleClicked(int row,const juce::MouseEvent&)override
        {if(!isSet){owner.suggestionList.selectRow(row);owner.addTrack();}}
        juce::var getDragSourceDescription(const juce::SparseSet<int>& rows)override
        {
            if(rows.size()!=1)return {};
            const auto* h=owner.hitAt(isSet,rows[0]);
            if(h&&!h->path.empty()&&juce::File::isAbsolutePath(js(h->path))&&juce::File(js(h->path)).existsAsFile())return js(h->path);
            return {};
        }
    };
    std::shared_ptr<const std::vector<rbsmart::SetCandidate>> catalog;
    std::vector<Hit> sequence;
    std::vector<size_t> suggestions;
    Rows setModel{*this,true},suggestModel{*this,false};
    juce::ListBox setList,suggestionList;
    juce::Label title,subtitle,setTitle,nextTitle,status;
    juce::ComboBox duration,perTrack,mode,bpmGap;
    juce::TextEditor genre,startYear,endYear;
    juce::ToggleButton localOnly;
    juce::TextButton generate,apply,add,bridge,remove,up,down,clear,exportCsv,exportM3u;
    juce::ThreadPool worker{1};
    std::shared_ptr<std::atomic<bool>> cancelled=std::make_shared<std::atomic<bool>>(false);
    std::unique_ptr<juce::FileChooser> chooser;
    bool generating=false;
    static juce::String js(const std::string& s){return juce::String::fromUTF8(s.c_str());}
    static juce::String cue(const Hit* a,const Hit& b,double tolerance)
    {
        if(!a)return "Inicio del set";
        auto t=rbsmart::transition(*a,b);
        juce::String s;
        if(t.smooth(tolerance))s="Mezcla compatible";
        else
        {
            if(!t.bpmKnown)s="BPM ?";
            else if(t.bpmGap>tolerance)s="Cambio "+juce::String(t.bpmGap,1)+" BPM";
            if(!t.keyKnown){if(s.isNotEmpty())s+=" | ";s+="Key ?";}
            else if(!t.harmonic){if(s.isNotEmpty())s+=" | ";s+="Cambio de Key";}
            if(s.isEmpty())s="Revisar transicion";
        }
        if(t.genreChange)s+=" | Cambio de estilo";
        return s;
    }
    static juce::String transitionTip(const Hit* a,const Hit& b,double tolerance)
    {
        if(!a)return "Inicio";
        auto t=rbsmart::transition(*a,b);
        if(!t.bpmKnown||!t.keyKnown)return "Verifica BPM/Key antes de mezclar";
        if(!t.harmonic||t.bpmGap>tolerance)return "Considera corte, echo out o pista puente";
        return "Prueba mezcla gradual con Key Lock";
    }
    int targetMinutes()const{return duration.getSelectedId();}
    double minutesPerTrack()const{return perTrack.getSelectedId()/10.0;}
    size_t targetCount()const{return rbsmart::targetTracks(targetMinutes(),minutesPerTrack());}
    rbsmart::SetOptions options()const
    {
        rbsmart::SetOptions o;
        o.firstYear=startYear.getText().getIntValue();o.lastYear=endYear.getText().getIntValue();
        o.genre=genre.getText().toStdString();o.localOnly=localOnly.getToggleState();
        o.strict=mode.getSelectedId()==1;o.maxBpmGap=bpmGap.getSelectedId();return o;
    }
    bool valid(const rbsmart::SetOptions& o)const
    {
        return (startYear.getText().isEmpty()||(o.firstYear>=1900&&o.firstYear<=2100))
            &&(endYear.getText().isEmpty()||(o.lastYear>=1900&&o.lastYear<=2100))
            &&(!o.firstYear||!o.lastYear||o.firstYear<=o.lastYear);
    }
    const Hit* hitAt(bool isSet,int row)const
    {
        if(row<0)return nullptr;
        auto i=static_cast<size_t>(row);
        if(isSet)return i<sequence.size()?&sequence[i]:nullptr;
        return i<suggestions.size()?&(*catalog)[suggestions[i]].hit:nullptr;
    }
    void drawRow(bool isSet,int row,juce::Graphics& g,int w,int h,bool selected)
    {
        const auto* hit=hitAt(isSet,row);if(!hit)return;
        const Hit* previous=isSet?(row>0?&sequence[static_cast<size_t>(row-1)]:nullptr):(sequence.empty()?nullptr:&sequence.back());
        const auto t=previous?rbsmart::transition(*previous,*hit):rbsmart::Transition{};
        g.fillAll(selected?juce::Colour(34,74,93):(row%2?juce::Colour(25,34,47):juce::Colour(19,27,39)));
        auto accent=!previous||t.smooth(bpmGap.getSelectedId())?juce::Colour(99,217,202):juce::Colour(245,180,100);
        g.setColour(accent);g.fillRect(3,7,3,h-14);
        const auto prefix=isSet?juce::String(row+1)+". ":juce::String{};
        g.setColour(juce::Colours::white);g.setFont(juce::Font(14.0f,juce::Font::bold));
        g.drawText(prefix+js(hit->title),12,3,w-112,19,juce::Justification::centredLeft,true);
        g.setFont(juce::Font(11.5f));g.setColour(juce::Colour(169,188,205));
        auto detail=js(hit->artist);
        if(rbsmart::releaseConfidence(*hit)>0)detail+=" | "+juce::String(hit->year);
        if(!hit->genre.empty())detail+=" | "+js(hit->genre);
        g.drawText(detail,12,22,w-22,15,juce::Justification::centredLeft,true);
        g.setColour(accent);g.drawText(cue(previous,*hit,bpmGap.getSelectedId()),12,38,w-22,14,juce::Justification::centredLeft,true);
        g.setColour(juce::Colour(127,222,233));g.setFont(juce::Font(12.0f,juce::Font::bold));
        g.drawText((hit->key.empty()?juce::String("Key ?"):js(hit->key))+" | "+(rbsmart::hasBpm(hit->bpm)?juce::String(hit->bpm,0):juce::String("?")),
                   w-102,3,92,19,juce::Justification::centredRight,true);
        g.setFont(juce::Font(10.5f));g.setColour(juce::Colour(169,188,205));
        g.drawText(hit->path.empty()?"CATALOGO":"LOCAL",w-102,52,92,13,juce::Justification::centredRight,true);
        g.drawText(transitionTip(previous,*hit,bpmGap.getSelectedId()),12,52,w-112,13,juce::Justification::centredLeft,true);
    }
    void setBusy(bool value)
    {
        generating=value;
        juce::Component* controls[]={&duration,&perTrack,&mode,&bpmGap,&genre,&startYear,&endYear,&localOnly,&generate,&apply,&add,&bridge,&remove,&up,&down,&clear,&exportCsv,&exportM3u};
        for(auto* c:controls)c->setEnabled(!value);
    }
    void refresh()
    {
        if(generating)return;
        const auto o=options();
        if(!valid(o))
        {
            suggestions.clear();suggestionList.updateContent();status.setText("Revisa el rango de anios (1900-2100).",juce::dontSendNotification);return;
        }
        suggestions=rbsmart::setSuggestions(*catalog,sequence,o);
        setList.updateContent();setList.repaint();suggestionList.updateContent();suggestionList.deselectAllRows();suggestionList.repaint();
        setTitle.setText("Mi set  |  "+juce::String(static_cast<int>(sequence.size()))+"/"+juce::String(static_cast<int>(targetCount()))+" pistas",juce::dontSendNotification);
        juce::String message=juce::String(sequence.size()*minutesPerTrack(),1)+" min planificados / "+juce::String(targetMinutes())+" min objetivo";
        if(suggestions.empty())message+=" | Sin mas coincidencias. Revisa filtros o modo flexible.";
        else message+=" | "+juce::String(static_cast<int>(suggestions.size()))+" siguientes sugeridas";
        status.setText(message,juce::dontSendNotification);
    }
    void addTrack()
    {
        if(generating||sequence.size()>=240)return;
        auto* h=hitAt(false,suggestionList.getSelectedRow());
        if(h){sequence.push_back(*h);refresh();setList.selectRow(static_cast<int>(sequence.size())-1);setList.scrollToEnsureRowIsOnscreen(static_cast<int>(sequence.size())-1);}
    }
    void addBridge()
    {
        if(generating||sequence.size()>238)return;
        auto* selected=hitAt(false,suggestionList.getSelectedRow());
        if(!selected||sequence.empty()){status.setText("Selecciona la cancion destino y ten al menos una pista en el set.",juce::dontSendNotification);return;}
        const auto destination=*selected;const auto o=options();if(!valid(o)){refresh();return;}
        if(rbsmart::transition(sequence.back(),destination).smooth(o.maxBpmGap)){status.setText("La transicion ya es compatible. No necesita pista puente.",juce::dontSendNotification);return;}
        const auto i=rbsmart::findBridge(*catalog,sequence,destination,o);
        if(i==catalog->size()){status.setText("No hay pista puente compatible con ambos temas en estos filtros.",juce::dontSendNotification);return;}
        auto name=js((*catalog)[i].hit.title);sequence.push_back((*catalog)[i].hit);sequence.push_back(destination);refresh();
        status.setText("Puente anadido: "+name+" | luego la pista destino",juce::dontSendNotification);
    }
    void move(int delta)
    {
        int i=setList.getSelectedRow(),j=i+delta;
        if(generating||i<0||j<0||static_cast<size_t>(i)>=sequence.size()||static_cast<size_t>(j)>=sequence.size())return;
        std::swap(sequence[static_cast<size_t>(i)],sequence[static_cast<size_t>(j)]);refresh();setList.selectRow(j);
    }
    void complete()
    {
        if(generating||!valid(options())){refresh();return;}
        if(sequence.size()>=targetCount()){status.setText("Objetivo alcanzado. Puedes editar, ampliar o exportar.",juce::dontSendNotification);return;}
        setBusy(true);status.setText("Ordenando canciones por BPM, Key y estilo...",juce::dontSendNotification);
        const auto o=options();const auto target=targetCount();auto current=sequence;
        const auto data=catalog;cancelled->store(false);
        juce::Component::SafePointer<SmartSetPanel> safe(this);
        worker.addJob(std::function<void()>([safe,data,o,target,current=std::move(current),stop=cancelled]()mutable{
            while(!stop->load()&&current.size()<target)
            {
                const auto next=rbsmart::setSuggestions(*data,current,o,1);
                if(next.empty())break;
                current.push_back((*data)[next.front()].hit);
            }
            if(stop->load())return;
            juce::MessageManager::callAsync([safe,current=std::move(current)]()mutable{
                if(auto* self=safe.getComponent())
                {
                    self->sequence=std::move(current);self->setBusy(false);self->refresh();
                }
            });
        }));
    }
    void save(bool m3u)
    {
        if(sequence.empty()){status.setText("Agrega canciones primero.",juce::dontSendNotification);return;}
        if(chooser)return;
        const auto data=sequence;const auto tol=options().maxBpmGap;const auto time=minutesPerTrack();
        chooser=std::make_unique<juce::FileChooser>(m3u?"Exportar pistas locales M3U8":"Exportar plan de set CSV",
            juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(m3u?"RB-Set.m3u8":"RB-Set.csv"),m3u?"*.m3u8":"*.csv");
        juce::Component::SafePointer<SmartSetPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::saveMode|juce::FileBrowserComponent::canSelectFiles|juce::FileBrowserComponent::warnAboutOverwriting,
            [safe,m3u,data,tol,time](const juce::FileChooser& fc){
                if(auto* self=safe.getComponent())
                {
                    auto f=fc.getResult();
                    if(f!=juce::File{})
                    {
                        int count=0;juce::String content=m3u?"#EXTM3U\n":"orden,artista,titulo,anio_estreno,origen_anio,key,bpm,genero,minutos_planificados,transicion,consejo,archivo\n";
                        for(size_t i=0;i<data.size();++i)
                        {
                            const auto& h=data[i];const Hit* prev=i?&data[i-1]:nullptr;
                            if(m3u)
                            {
                                if(h.path.empty()||h.path.find_first_of("\r\n")!=std::string::npos||!juce::File::isAbsolutePath(js(h.path))||!juce::File(js(h.path)).existsAsFile())continue;
                                content+=js(h.path)+"\n";++count;
                            }
                            else
                            {
                                // Escape spreadsheet formula prefixes in untrusted catalog strings.
                                auto q=[](std::string s){if(!s.empty()&&std::string("=+-@\t\r").find(s[0])!=std::string::npos)s="'"+s;return js(rbsmart::quote(s));};
                                content+=juce::String(static_cast<int>(i+1))+","+q(h.artist)+","+q(h.title)+","+
                                    (rbsmart::releaseConfidence(h)>0?juce::String(h.year):juce::String{})+","+q(h.yearKind)+","+q(h.key)+","+
                                    (rbsmart::hasBpm(h.bpm)?juce::String(h.bpm,2):juce::String{})+","+q(h.genre)+","+juce::String(time,1)+","+
                                    q(cue(prev,h,tol).toStdString())+","+q(transitionTip(prev,h,tol).toStdString())+","+q(h.path)+"\n";
                                ++count;
                            }
                        }
                        if(count==0)self->status.setText("No hay archivos locales disponibles para M3U8. Exporta CSV.",juce::dontSendNotification);
                        else if(f.replaceWithText(content,false,false))self->status.setText("Exportado: "+juce::String(count)+"/"+juce::String(static_cast<int>(data.size()))+" pistas",juce::dontSendNotification);
                        else self->status.setText("No se pudo guardar el archivo.",juce::dontSendNotification);
                    }
                    // Release the chooser after its callback has returned.
                    juce::MessageManager::callAsync([safe]{if(auto* p=safe.getComponent())p->chooser.reset();});
                }
            });
    }
public:
    SmartSetPanel(std::vector<rbsmart::SetCandidate> pool,Hit seed,bool haveSeed)
        :catalog(std::make_shared<const std::vector<rbsmart::SetCandidate>>(std::move(pool)))
    {
        setSize(850,620);
        if(haveSeed&&!seed.title.empty())sequence.push_back(std::move(seed));
        title.setText("RB SET INTELIGENTE",juce::dontSendNotification);title.setFont(juce::Font(22.0f,juce::Font::bold));
        subtitle.setText("Plan de sesion | Anade, ordena y exporta pistas. Tiempo estimado, no mezcla de audio.",juce::dontSendNotification);
        setTitle.setText("Mi set",juce::dontSendNotification);nextTitle.setText("Siguiente pista | Doble clic para anadir",juce::dontSendNotification);
        for(auto* l:{&title,&subtitle,&setTitle,&nextTitle,&status}){addAndMakeVisible(l);l->setColour(juce::Label::textColourId,juce::Colour(222,235,244));}
        for(auto* b:{&generate,&apply,&add,&bridge,&remove,&up,&down,&clear,&exportCsv,&exportM3u})
        {addAndMakeVisible(b);b->setColour(juce::TextButton::buttonColourId,juce::Colour(37,58,75));}
        generate.setButtonText("Completar set");generate.setColour(juce::TextButton::buttonColourId,juce::Colour(23,111,140));
        apply.setButtonText("Buscar siguientes");add.setButtonText("+ Anadir al set");bridge.setButtonText("Puente + destino");bridge.setTooltip("Busca una pista intermedia compatible con la ultima y la sugerencia seleccionada; anade ambas.");remove.setButtonText("Quitar");up.setButtonText("Subir");down.setButtonText("Bajar");clear.setButtonText("Vaciar");exportCsv.setButtonText("Exportar CSV");exportM3u.setButtonText("Exportar M3U8");
        for(auto* c:{&duration,&perTrack,&mode,&bpmGap})addAndMakeVisible(c);
        for(int m:{30,60,90,120})duration.addItem(juce::String(m)+" min de set",m);duration.setSelectedId(60,juce::dontSendNotification);
        for(int m:{20,25,30,40})perTrack.addItem(juce::String(m/10.0,1)+" min/pista",m);perTrack.setSelectedId(25,juce::dontSendNotification);
        mode.addItem("Key + BPM compatibles",1);mode.addItem("Flexible (avisos)",2);mode.setSelectedId(1,juce::dontSendNotification);
        for(int gap:{3,6,10,15})bpmGap.addItem("Max "+juce::String(gap)+" BPM",gap);bpmGap.setSelectedId(6,juce::dontSendNotification);
        for(auto* e:{&genre,&startYear,&endYear}){addAndMakeVisible(e);e->setColour(juce::TextEditor::backgroundColourId,juce::Colour(20,27,38));e->setColour(juce::TextEditor::textColourId,juce::Colours::white);e->onReturnKey=[this]{refresh();};}
        genre.setTextToShowWhenEmpty("Genero (ej. reggaeton)",juce::Colours::grey);
        startYear.setTextToShowWhenEmpty("Desde anio",juce::Colours::grey);endYear.setTextToShowWhenEmpty("Hasta anio",juce::Colours::grey);
        startYear.setInputRestrictions(4,"0123456789");endYear.setInputRestrictions(4,"0123456789");
        localOnly.setButtonText("Solo biblioteca");localOnly.setToggleState(true,juce::dontSendNotification);addAndMakeVisible(localOnly);
        for(auto* l:{&setList,&suggestionList}){addAndMakeVisible(l);l->setRowHeight(69);l->setColour(juce::ListBox::backgroundColourId,juce::Colour(17,24,35));}
        setList.setModel(&setModel);suggestionList.setModel(&suggestModel);
        duration.onChange=perTrack.onChange=mode.onChange=bpmGap.onChange=[this]{refresh();};localOnly.onClick=[this]{refresh();};
        generate.onClick=[this]{complete();};apply.onClick=[this]{refresh();};add.onClick=[this]{addTrack();};bridge.onClick=[this]{addBridge();};
        remove.onClick=[this]{int i=setList.getSelectedRow();if(!generating&&i>=0&&static_cast<size_t>(i)<sequence.size()){sequence.erase(sequence.begin()+i);refresh();setList.selectRow(juce::jmin(i,static_cast<int>(sequence.size())-1));}};
        up.onClick=[this]{move(-1);};down.onClick=[this]{move(1);};clear.onClick=[this]{if(!generating){sequence.clear();refresh();}};
        exportCsv.onClick=[this]{save(false);};exportM3u.onClick=[this]{save(true);};
        refresh();
    }
    ~SmartSetPanel()override
    {
        cancelled->store(true);worker.removeAllJobs(true,5000);setList.setModel(nullptr);suggestionList.setModel(nullptr);
    }
    void paint(juce::Graphics& g)override{g.fillAll(juce::Colour(17,23,34));}
    void resized()override
    {
        auto area=getLocalBounds().reduced(13);
        title.setBounds(area.removeFromTop(32));subtitle.setBounds(area.removeFromTop(25));
        auto first=area.removeFromTop(32);duration.setBounds(first.removeFromLeft(133));first.removeFromLeft(6);perTrack.setBounds(first.removeFromLeft(130));first.removeFromLeft(6);mode.setBounds(first.removeFromLeft(205));first.removeFromLeft(6);bpmGap.setBounds(first.removeFromLeft(110));first.removeFromLeft(6);localOnly.setBounds(first);
        area.removeFromTop(6);auto filters=area.removeFromTop(32);
        genre.setBounds(filters.removeFromLeft(200));filters.removeFromLeft(6);startYear.setBounds(filters.removeFromLeft(100));filters.removeFromLeft(6);endYear.setBounds(filters.removeFromLeft(100));filters.removeFromLeft(6);apply.setBounds(filters.removeFromLeft(156));filters.removeFromLeft(6);generate.setBounds(filters);
        area.removeFromTop(8);
        status.setBounds(area.removeFromBottom(28));auto exports=area.removeFromBottom(33);exportM3u.setBounds(exports.removeFromRight(145));exports.removeFromRight(6);exportCsv.setBounds(exports.removeFromRight(145));
        area.removeFromBottom(6);
        auto left=area.removeFromLeft((area.getWidth()-10)/2);area.removeFromLeft(10);
        setTitle.setBounds(left.removeFromTop(26));nextTitle.setBounds(area.removeFromTop(26));
        auto edit=left.removeFromBottom(32);int bw=(edit.getWidth()-15)/4;
        up.setBounds(edit.removeFromLeft(bw));edit.removeFromLeft(5);down.setBounds(edit.removeFromLeft(bw));edit.removeFromLeft(5);remove.setBounds(edit.removeFromLeft(bw));edit.removeFromLeft(5);clear.setBounds(edit);
        auto nextButtons=area.removeFromBottom(32);add.setBounds(nextButtons.removeFromLeft((nextButtons.getWidth()-6)/2));nextButtons.removeFromLeft(6);bridge.setBounds(nextButtons);left.removeFromBottom(5);area.removeFromBottom(5);setList.setBounds(left);suggestionList.setBounds(area);
    }
};
