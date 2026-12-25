#pragma once
#include "NextTrackCore.h"
#include <map>
#include <set>
#include <iomanip>

namespace rbsmart {
struct DJSetTrack {
    std::string source,artist,title,version,genre,key;
    int order=0,energy=0;
    double bpm=0;
    std::string fullTitle()const{return version.empty()?title:title+" "+version;}
};
inline std::string djIdentity(const std::string& artist,const std::string& title)
{return genreFold(artist)+"|"+genreFold(title);}
inline std::string djIdentity(const DJSetTrack& t){return djIdentity(t.artist,t.fullTitle());}
inline const char* djTrackHeader(){return "set\torden\tartista\ttitulo\tversion\tgenero\tbpm\tkey\tenergia\n";}
inline bool djInt(const std::string& s,int lo,int hi,int& out)
{
    if(s.empty()||s.size()>8||!std::all_of(s.begin(),s.end(),[](unsigned char c){return std::isdigit(c);}))return false;
    const int n=std::atoi(s.c_str());if(n<lo||n>hi)return false;out=n;return true;
}
struct DJLearning {
    static constexpr size_t maxRows=5000;
    std::map<std::pair<std::string,int>,DJSetTrack> rows;
    std::unordered_map<std::string,int> genreEdges,trackEdges;
    std::unordered_map<std::string,std::pair<int,int>> energies;
    void rebuild()
    {
        genreEdges.clear();trackEdges.clear();energies.clear();
        const DJSetTrack* prev=nullptr;
        for(const auto& row:rows)
        {
            const auto& t=row.second;
            if(t.energy){auto& e=energies[djIdentity(t)];e.first+=t.energy;++e.second;}
            if(prev&&prev->source==t.source&&prev->order+1==t.order)
            {
                ++trackEdges[djIdentity(*prev)+"->"+djIdentity(t)];
                for(const auto& a:genreCodes(prev->genre))for(const auto& b:genreCodes(t.genre))++genreEdges[a+"->"+b];
            }
            prev=&t;
        }
    }
    struct Imported{int added=0,duplicates=0,rejected=0;};
    Imported import(const std::string& data)
    {
        Imported result;std::istringstream stream(data);std::string line;
        while(std::getline(stream,line))
        {
            if(line.compare(0,3,"\xef\xbb\xbf")==0)line.erase(0,3);
            if(!line.empty()&&line.back()=='\r')line.pop_back();
            if(line.empty()||line=="set\torden\tartista\ttitulo\tversion\tgenero\tbpm\tkey\tenergia")continue;
            std::vector<std::string> c;size_t pos=0;
            for(;;){auto tab=line.find('\t',pos);c.push_back(trim(line.substr(pos,tab-pos)));if(tab==std::string::npos)break;pos=tab+1;}
            if(c.size()!=9||std::any_of(c.begin(),c.end(),[](const auto& s){return s.size()>300;})||
                c[0].empty()||genreFold(c[2]).empty()||genreFold(c[3]).empty()){++result.rejected;continue;}
            DJSetTrack t;t.source=c[0];t.artist=c[2];t.title=c[3];t.version=c[4];t.genre=c[5];
            if(!djInt(c[1],1,100000,t.order)||(!c[8].empty()&&!djInt(c[8],1,5,t.energy))){++result.rejected;continue;}
            if(!c[6].empty()){
                char* e=nullptr;t.bpm=std::strtod(c[6].c_str(),&e);
                if(e!=c[6].c_str()+c[6].size()||!std::isfinite(t.bpm)||!hasBpm(t.bpm)){++result.rejected;continue;}
            }
            t.key=key(c[7]);if(!c[7].empty()&&t.key.empty()){++result.rejected;continue;}
            const auto id=std::make_pair(t.source,t.order);auto it=rows.find(id);
            if(it!=rows.end()){
                const auto& old=it->second;
                if(djIdentity(old)==djIdentity(t)&&old.genre==t.genre&&old.bpm==t.bpm&&old.key==t.key&&old.energy==t.energy)++result.duplicates;
                else ++result.rejected;
            }else if(rows.size()<maxRows){rows.emplace(id,std::move(t));++result.added;}
            else ++result.rejected;
        }
        rebuild();return result;
    }
    std::string serialize()const
    {
        std::ostringstream out;out<<djTrackHeader()<<std::setprecision(10);
        for(const auto& row:rows){const auto& t=row.second;out<<t.source<<'\t'<<t.order<<'\t'<<t.artist<<'\t'<<t.title<<'\t'<<t.version<<'\t'<<t.genre<<'\t';
            if(t.bpm>0)out<<t.bpm;
            out<<'\t'<<t.key<<'\t';if(t.energy)out<<t.energy;out<<'\n';}
        return out.str();
    }
    int genreVotes(const std::vector<std::string>& a,const std::vector<std::string>& b)const
    {
        int n=0;for(const auto& x:a)for(const auto& y:b){auto i=genreEdges.find(x+"->"+y);if(i!=genreEdges.end())n+=i->second;}return n;
    }
    int trackVotes(const std::string& a,const std::string& b)const
    {auto i=trackEdges.find(a+"->"+b);return i==trackEdges.end()?0:i->second;}
    double energy(const std::string& id)const
    {auto i=energies.find(id);return i==energies.end()?0:double(i->second.first)/i->second.second;}
};
// Audio-only aggregate pulse measurements from the four user-supplied videos.
// Genre and artist affinity for the cumbia sets comes from their declared titles,
// not automatic recognition of individual songs or observed song transitions.
struct DJProfile {
    const char* name;double low,median,high;int seconds,windows;
    const char* declaredGenre;const char* declaredArtists;
};
inline constexpr DJProfile djProfiles[]={
    {"DJ Francis ft. DJ Zelgo - Megamix Variado Vol. 04",75.0,101.3,127.3,2232,74,"",""},
    {"Discoteca Mix Variado Full Bailables 2025",96.4,103.6,128.1,2879,96,"",""},
    {"Mix Cumbia Peruana 2026",101.7,113.8,127.0,3488,116,"Cumbia","La Bella Luz;Bella Luz;Grupo 5;Corazon Serrano;Son del Duke"},
    {"Mix Cumbias Peruanas 2025 Vol. 2",102.0,116.8,129.8,3836,128,"Cumbia","La Bella Luz;Bella Luz;Corazon Serrano;Son del Duke"}
};
inline constexpr int djProfileCount=static_cast<int>(sizeof(djProfiles)/sizeof(djProfiles[0]));
inline const DJProfile* djProfileAt(int id)
{return id>0&&id<=djProfileCount?&djProfiles[id-1]:nullptr;}
inline std::unordered_set<std::string> djProfileArtistIds(const DJProfile* p)
{
    std::unordered_set<std::string> ids;
    if(!p)return ids;
    std::istringstream in(p->declaredArtists);std::string artist;
    while(std::getline(in,artist,';')){auto id=genreFold(artist);if(!id.empty())ids.insert(std::move(id));}
    return ids;
}
struct DJOptions{
    std::string target,text;
    bool related=false;
    int energy=0; // -1 lower, 0 maintain, +1 raise (BPM proxy when no curated rating)
    const DJProfile* profile=nullptr;
    size_t length=1;
};
inline bool djBlue(const Hit& a,const Hit& b)
{return hasBpm(a.bpm)&&hasBpm(b.bpm)&&100*std::abs(b.bpm-a.bpm)/a.bpm<=8&&!key(a.key).empty()&&!key(b.key).empty()&&compatible(key(a.key),key(b.key));}
struct DJChoice{NextChoice choice;bool cross=false,referenceDJ=false,target=false,blue=false;double cost=0;};
template<class Allowed>
std::vector<DJChoice> djRank(const std::vector<Hit>& catalog,const LiveGenreIndex& idx,const Hit& seed,
    const NextTrackModel& model,const DJLearning& learned,const DJOptions& options,Allowed allowed,size_t limit)
{
    if(seed.path.empty()||seed.title.empty()||idx.prepared.size()!=catalog.size()||!limit)return {};
    const auto sg=genreCodes(seed.genre),tg=genreCodes(options.target);
    const auto sk=key(seed.key),sid=liveId(seed),sa=NextTrackModel::artistId(seed),sf=parentFolder(seed.path);
    const auto seedTrack=djIdentity(seed.artist,seed.title),q=genreFold(options.text);
    const bool st=hasBpm(seed.bpm);if(!st&&sk.empty())return {};
    const auto se=learned.energy(seedTrack);
    const auto profileGenres=options.profile?genreCodes(options.profile->declaredGenre):std::vector<std::string>{};
    const auto profileArtists=djProfileArtistIds(options.profile);
    std::vector<DJChoice> list;
    const bool reached=genreIntersects(sg,tg);
    for(size_t i=0;i<catalog.size();++i)
    {
        const auto& h=catalog[i];const auto& p=idx.prepared[i];
        if(h.path.empty()||h.path==seed.path||p.id==sid||!allowed(h)||model.recentlyPlayed(h,p.id))continue;
        if(!q.empty()&&p.artist.find(q)==std::string::npos&&p.title.find(q)==std::string::npos)continue;
        const bool tk=st&&hasBpm(h.bpm),kk=!sk.empty()&&!p.key.empty();
        const double delta=tk?100*(h.bpm-seed.bpm)/seed.bpm:0,dist=std::abs(delta);
        const bool tm=tk&&dist<=8,km=kk&&compatible(sk,p.key),strict=tm&&km;
        if((tk&&!tm)||(kk&&!km)||(!tm&&!km)||(options.length>1&&!strict))continue;
        auto g=p.genres;bool inferred=false;
        if(g.empty()||std::all_of(g.begin(),g.end(),broadGenre))
        {auto guess=idx.estimatedArtistGenre(h.artist);if(!guess.empty()&&(g.empty()||relatedGenre(g,{guess}))){g={guess};inferred=true;}}
        const bool same=genreIntersects(sg,g),rel=relatedGenre(sg,g),target=genreIntersects(tg,g);
        const auto candidateTrack=p.artist+"|"+p.title;
        const int gv=learned.genreVotes(sg,g),tv=learned.trackVotes(seedTrack,candidateTrack);
        const bool context=(!sa.empty()&&sa==p.artist)||(!sf.empty()&&sf==p.folder);
        const bool cross=!same&&strict&&((!tg.empty()&&target)||((options.related||!tg.empty())&&(rel||gv>0||tv>0)));
        NextFit fit;
        if(same)fit=strict?NextFit::exact:NextFit::partial;
        else if(cross)fit=NextFit::related;
        else if(strict&&(sg.empty()||g.empty())&&context)fit=NextFit::unknownGenre;
        else continue;
        // Once a target is reached prefer staying in it. Before reaching it,
        // allow related or learned intermediary genres, never incompatible BPM/key.
        const double personal=model.bonus(sa,p.artist);
        double cost=(km?(sk==p.key?0:9):18)+(tm?dist*2.7:20)+(inferred?2:0);
        cost+=releaseConfidence(seed)>0&&releaseConfidence(h)>0?std::min(9.0,0.7*std::abs(double(seed.year-h.year))):5;
        cost+=h.rank>0&&h.rank<999999?std::min(5.0,std::log1p(double(h.rank))):5;
        cost-=personal+std::min(8.0,2.0*std::log1p(double(gv))+4.0*std::log1p(double(tv)));
        cost+=same?0:12;
        if(!strict)cost+=60;
        if(!tg.empty())cost+=target?(reached?-12:-34):0;
        if(tm){
            if(options.energy==0)cost+=dist*0.6;
            else {const double ce=learned.energy(candidateTrack);
                if(se>0&&ce>0)cost-=std::clamp((ce-se)*options.energy,-4.0,4.0)*4;
                else {const auto direction=delta*options.energy;cost-=direction*2.8;if(direction<=0)cost+=8;}
            }
        }
        // Soft affinity only, never admits a track rejected by the musical checks above.
        // The median is a pulse estimate (possibly half/double-time).
        if(options.profile&&hasBpm(h.bpm))cost+=std::min(10.0,std::abs(h.bpm-options.profile->median)*0.15);
        if(!profileGenres.empty()&&genreIntersects(profileGenres,g))cost-=3.0;
        if(profileArtists.count(p.artist))cost-=3.0;
        list.push_back({{i,fit,cost,dist,personal,tm,km,km&&sk==p.key,inferred},cross,gv>0||tv>0,target,strict,cost});
    }
    std::sort(list.begin(),list.end(),[&](const DJChoice& a,const DJChoice& b){
        if(a.cost!=b.cost)return a.cost<b.cost;
        return catalog[a.choice.index].path<catalog[b.choice.index].path;
    });
    std::vector<DJChoice> out;std::unordered_set<std::string> ids,paths;
    for(const auto& c:list){const auto i=c.choice.index;if(ids.count(idx.prepared[i].id)||paths.count(catalog[i].path))continue;
        ids.insert(idx.prepared[i].id);paths.insert(catalog[i].path);out.push_back(c);if(out.size()==limit)break;}
    return out;
}
struct DJPlan{std::vector<DJChoice> steps;bool reached=false;};
template<class Allowed>
DJPlan djPlan(const std::vector<Hit>& catalog,const LiveGenreIndex& idx,const Hit& seed,const NextTrackModel& model,
    const DJLearning& learned,const DJOptions& o,Allowed allowed)
{
    const auto target=genreCodes(o.target);
    const auto seedId=liveId(seed);
    if(o.length<=1){auto r=djRank(catalog,idx,seed,model,learned,o,allowed,160);
        const bool reached=std::any_of(r.begin(),r.end(),[](const auto& x){return x.target;});return {std::move(r),reached};}
    struct Path{std::vector<DJChoice> steps;double score=0;bool reached=false;};
    std::vector<Path> beam{{{},0,genreIntersects(genreCodes(seed.genre),target)}};Path best=beam.front();
    auto better=[&](const Path& a,const Path& b){
        if(!target.empty()&&a.reached!=b.reached)return a.reached;
        if(a.steps.size()!=b.steps.size())return a.steps.size()>b.steps.size();
        return a.score<b.score;};
    for(size_t depth=0;depth<std::min<size_t>(10,o.length);++depth){
        std::vector<Path> expanded;
        for(const auto& path:beam){
            const auto& from=path.steps.empty()?seed:catalog[path.steps.back().choice.index];
            auto opts=o;if(depth>0)opts.text.clear();
            std::unordered_set<std::string> usedIds{seedId},usedPaths{seed.path};
            for(const auto& s:path.steps){usedIds.insert(idx.prepared[s.choice.index].id);usedPaths.insert(catalog[s.choice.index].path);}
            auto r=djRank(catalog,idx,from,model,learned,opts,[&](const Hit& h){
                if(!allowed(h)||usedPaths.count(h.path))return false;
                const size_t i=static_cast<size_t>(&h-catalog.data());return !usedIds.count(idx.prepared[i].id);
            },5);
            for(auto c:r){Path next=path;c.blue=djBlue(seed,catalog[c.choice.index]);next.steps.push_back(c);
                next.score+=c.cost;next.reached=next.reached||c.target;expanded.push_back(std::move(next));}
        }
        if(expanded.empty())break;
        std::stable_sort(expanded.begin(),expanded.end(),better);
        if(expanded.size()>3)expanded.resize(3);
        beam=std::move(expanded);if(better(beam.front(),best))best=beam.front();
    }
    return {std::move(best.steps),best.reached};
}
struct DJWant{DJSetTrack track;std::set<std::string> sources;std::string state;};
inline std::vector<DJWant> djWishlist(const DJLearning& model,const std::vector<Hit>& library,bool complete)
{
    std::unordered_set<std::string> ids;
    for(const auto& h:library)ids.insert(djIdentity(h.artist,h.title));
    std::map<std::string,DJWant> unique;
    for(const auto& r:model.rows){const auto& t=r.second;const auto id=djIdentity(t);
        auto& w=unique[id];if(w.sources.empty()){w.track=t;
            w.state=ids.count(id)?"En biblioteca":(!t.version.empty()&&ids.count(djIdentity(t.artist,t.title))?"Version por verificar":(complete?"No encontrado":"Pendiente de escaneo"));}
        w.sources.insert(t.source);}
    std::vector<DJWant> out;for(auto& u:unique)out.push_back(std::move(u.second));
    std::stable_sort(out.begin(),out.end(),[](const auto& a,const auto& b){
        if((a.state=="En biblioteca")!=(b.state=="En biblioteca"))return a.state!="En biblioteca";
        return a.sources.size()>b.sources.size();});return out;
}
inline std::string djCsv(std::string v)
{
    if(!v.empty()&&(v[0]=='='||v[0]=='+'||v[0]=='-'||v[0]=='@'))v="'"+v;
    std::string out="\"";for(char c:v){if(c=='"')out+='"';out+=c;}return out+"\"";
}
inline std::string djExportWishlist(const std::vector<DJWant>& rows,bool csv)
{
    std::ostringstream out;
    if(csv)out<<"Estado,Prioridad,Artista,Titulo,Version,Genero,BPM,Key,Fuentes\n";
    else out<<"RB SMART MIX | Musica pendiente\nNo encontrado = sin coincidencia exacta de metadatos en el disco seleccionado. Verifica versiones.\n\n";
    for(const auto& w:rows){const auto& t=w.track;std::string sources;for(const auto& s:w.sources){if(!sources.empty())sources+="; ";sources+=s;}
        const std::string priority=w.sources.size()>1?"Alta":"Normal";
        if(csv)out<<djCsv(w.state)<<','<<djCsv(priority)<<','<<djCsv(t.artist)<<','<<djCsv(t.title)<<','<<djCsv(t.version)<<','<<djCsv(t.genre)<<','<<(t.bpm>0?std::to_string(t.bpm):"")<<','<<djCsv(t.key)<<','<<djCsv(sources)<<'\n';
        else out<<'['<<w.state<<"] "<<t.artist<<" - "<<t.fullTitle()<<" | "<<priority<<" | "<<t.genre<<" | "<<sources<<'\n';
    }
    return out.str();
}
}
