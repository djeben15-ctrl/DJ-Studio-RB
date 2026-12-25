#pragma once
#include "DJRecognitionCore.h"
#include <juce_gui_basics/juce_gui_basics.h>

class DJRecognitionReview final:public juce::Component,private juce::ListBoxModel
{
    using Report=rbsmart::recognition::Report;
    Report report;std::unordered_set<int> selected;
    std::function<void(const Report&,const std::vector<int>&)> commit;
    juce::Label heading,help,count;
    juce::ListBox rows;
    juce::TextButton all{"Marcar candidatos"},clear{"Desmarcar"},save{"Guardar confirmadas"},folder{"Ver archivo"};
    static juce::String str(const std::string& v){return juce::String::fromUTF8(v.c_str());}
    static juce::String time(double seconds){const int n=int(seconds);return juce::String(n/60)+":"+juce::String(n%60).paddedLeft('0',2);}
    void refresh(){count.setText(juce::String(static_cast<int>(selected.size()))+" filas marcadas | Solo guarda las verificadas",juce::dontSendNotification);save.setEnabled(!selected.empty());rows.repaint();}
public:
    DJRecognitionReview(Report r,std::unordered_set<int> initial,std::function<void(const Report&,const std::vector<int>&)> action)
        :report(std::move(r)),selected(std::move(initial)),commit(std::move(action))
    {
        setSize(620,510);
        heading.setText("DJ TRACK RECOGNITION",juce::dontSendNotification);heading.setFont(juce::Font(19,juce::Font::bold));
        help.setText(str(report.source)+" | "+juce::String(report.indexed)+" pistas indexadas.\n"+(report.complete?"Analisis finalizado. ":"Informe parcial. ")+"Pulsa filas para marcar. Comprueba en el video antes de guardar; tiempos aproximados.",juce::dontSendNotification);
        help.setFont(juce::Font(13));help.setMinimumHorizontalScale(0.8f);
        for(auto* c:{static_cast<juce::Component*>(&heading),static_cast<juce::Component*>(&help),static_cast<juce::Component*>(&count),static_cast<juce::Component*>(&rows),static_cast<juce::Component*>(&all),static_cast<juce::Component*>(&clear),static_cast<juce::Component*>(&save),static_cast<juce::Component*>(&folder)})addAndMakeVisible(c);
        rows.setModel(this);rows.setRowHeight(47);rows.setColour(juce::ListBox::backgroundColourId,juce::Colour(17,24,35));
        all.onClick=[this]{for(size_t i=0;i<report.segments.size();++i)if(report.segments[i].candidate)selected.insert(int(i));refresh();};
        clear.onClick=[this]{selected.clear();refresh();};
        folder.onClick=[this]{const auto i=rows.getSelectedRow();if(i>=0&&size_t(i)<report.segments.size()){
            juce::File f(str(report.segments[size_t(i)].track.path));if(f.existsAsFile())f.revealToUser();}};
        save.onClick=[this]{
            std::vector<int> ids(selected.begin(),selected.end());std::sort(ids.begin(),ids.end());
            juce::Component::SafePointer<DJRecognitionReview> safe(this);
            juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::QuestionIcon,"Confirmar aprendizaje",
                "Guarda solo las canciones que verificaste escuchando el video. Sustituye las confirmaciones anteriores de este mismo video; las demas referencias se conservan.",
                "Guardar","Cancelar",this,juce::ModalCallbackFunction::create([safe,ids=std::move(ids)](int result){
                    if(result)if(auto* view=safe.getComponent())if(view->commit)view->commit(view->report,ids);
                }));
        };
        rows.updateContent();refresh();
    }
    ~DJRecognitionReview()override{rows.setModel(nullptr);}
    int getNumRows()override{return int(report.segments.size());}
    void listBoxItemClicked(int row,const juce::MouseEvent&)override{
        if(row>=0&&size_t(row)<report.segments.size()&&report.segments[size_t(row)].candidate){
            if(!selected.erase(row))selected.insert(row);refresh();
        }
    }
    void paintListBoxItem(int row,juce::Graphics& g,int w,int h,bool active)override
    {
        if(row<0||size_t(row)>=report.segments.size())return;
        const auto& s=report.segments[size_t(row)];const bool checked=selected.count(row)!=0;
        g.fillAll(checked?juce::Colour(25,63,106):(active?juce::Colour(45,56,76):(row%2?juce::Colour(24,34,47):juce::Colour(18,27,39))));
        g.setColour(checked?juce::Colour(90,177,255):juce::Colour(157,171,188));
        g.setFont(juce::Font(12));g.drawText(checked?"SI":(s.candidate?"[ ]":"--"),4,2,28,h-4,juce::Justification::centred);
        g.setColour(juce::Colours::white);g.setFont(juce::Font(13,juce::Font::bold));
        g.drawText(time(s.from)+" - "+time(s.to)+(s.candidate?" | "+str(s.track.artist)+" - "+str(s.track.title):" | SIN IDENTIFICAR / AMBIGUO"),37,3,w-42,22,juce::Justification::centredLeft,true);
        g.setColour(juce::Colour(164,189,207));g.setFont(juce::Font(11));
        g.drawText(s.candidate?"Candidato local | evidencia "+juce::String(s.votes)+" | rival "+juce::String(s.runner):
            juce::String("No se aprende ninguna transicion a traves de este tramo."),37,24,w-42,18,juce::Justification::centredLeft,true);
    }
    void paint(juce::Graphics& g)override{g.fillAll(juce::Colour(17,23,34));}
    void resized()override{
        auto a=getLocalBounds().reduced(12);heading.setBounds(a.removeFromTop(29));help.setBounds(a.removeFromTop(54));
        auto bottom=a.removeFromBottom(34);save.setBounds(bottom.removeFromRight(155));bottom.removeFromRight(5);folder.setBounds(bottom.removeFromRight(100));
        all.setBounds(bottom.removeFromLeft(138));bottom.removeFromLeft(5);clear.setBounds(bottom.removeFromLeft(100));
        count.setBounds(a.removeFromBottom(26));rows.setBounds(a.reduced(0,4));
    }
};
