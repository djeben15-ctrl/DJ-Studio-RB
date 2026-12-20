#pragma once
#include "LiveGenreCore.h"
#include <sstream>
#include <deque>

namespace rbsmart {
// Lightweight local learning: count observed artist-to-artist transitions.
// This is a bounded, interpretable preference model, not an online service.
struct NextTrackModel
{
    std::unordered_map<std::string,int> transitions;
    std::deque<std::string> recentIds,recentPaths;
    std::string lastArtist,lastId;
    static constexpr size_t maxEdges=4096, maxRecent=16;
    static std::string artistId(const Hit& h)
    {
        auto a=genreFold(h.artist);
        return a.empty()||a=="artistasinetiqueta"||technicalDjPrefix(h.artist)?std::string{}:a;
    }
    bool recentlyPlayed(const Hit& h,const std::string& id)const
    {
        return std::find(recentIds.begin(),recentIds.end(),id)!=recentIds.end()||
            (!h.path.empty()&&std::find(recentPaths.begin(),recentPaths.end(),h.path)!=recentPaths.end());
    }
    bool observe(const Hit& h)
    {
        if(h.path.empty()||h.title.empty())return false;
        const auto id=liveId(h),artist=artistId(h);
        if(id==lastId||recentlyPlayed(h,id))return false;
        bool changed=false;
        if(!lastArtist.empty()&&!artist.empty())
        {
            const auto edge=lastArtist+"|"+artist;
            auto it=transitions.find(edge);
            if(it!=transitions.end()){if(it->second<100){++it->second;changed=true;}}
            else if(transitions.size()<maxEdges){transitions.emplace(edge,1);changed=true;}
        }
        lastArtist=artist;lastId=id;
        recentIds.push_back(id);recentPaths.push_back(h.path);
        if(recentIds.size()>maxRecent){recentIds.pop_front();recentPaths.pop_front();}
        return changed;
    }
    void endSequence(){lastArtist.clear();lastId.clear();}
    double bonus(const std::string& a,const std::string& b)const
    {
        if(a.empty()||b.empty())return 0;
        const auto it=transitions.find(a+"|"+b);
        return it==transitions.end()?0.0:std::min(5.0,2.0*std::log1p(double(it->second)));
    }
    std::string serialize()const
    {
        std::vector<std::pair<std::string,int>> rows(transitions.begin(),transitions.end());
        std::sort(rows.begin(),rows.end());
        std::string out;
        for(const auto& r:rows)out+=r.first+"\t"+std::to_string(r.second)+"\n";
        return out;
    }
    void restore(const std::string& data)
    {
        transitions.clear();std::istringstream in(data);std::string row;
        while(transitions.size()<maxEdges&&std::getline(in,row))
        {
            const auto tab=row.find('\t'),bar=row.find('|');
            if(tab==std::string::npos||bar==std::string::npos||bar==0||bar+1>=tab||tab>512)continue;
            auto a=row.substr(0,bar),b=row.substr(bar+1,tab-bar-1);
            if(a!=genreFold(a)||b!=genreFold(b))continue;
            const int count=std::atoi(row.c_str()+tab+1);
            if(count>0&&count<=100)transitions.emplace(a+"|"+b,count);
        }
    }
};
enum class NextFit { exact,partial,related,unknownGenre };
struct NextChoice
{
    size_t index=0;
    NextFit fit=NextFit::exact;
    double score=0,tempoPercent=0,learned=0;
    bool bpmMatch=false,keyMatch=false,keyExact=false,estimatedGenre=false;
};
inline bool genreIntersects(const std::vector<std::string>& a,const std::vector<std::string>& b)
{
    for(const auto& x:a)if(std::find(b.begin(),b.end(),x)!=b.end())return true;
    return false;
}
inline bool isGenreQuery(const std::string& text,const LiveGenreIndex& index)
{
    if(text.empty())return false;
    const auto codes=genreCodes(text);if(codes.empty())return false;
    return std::all_of(codes.begin(),codes.end(),[&](const std::string& g){
        return !namedGenre(g).empty()||index.buckets.count(g)>0;
    });
}
// Only a verified candidate path in the selected library is allowed. Known
// BPM or harmonic contradictions are hard exclusions, never overridden by
// play history, rank or release year. At least one musical dimension must match.
template<class Allowed>
std::vector<NextChoice> nextTracks(const std::vector<Hit>& catalog,const LiveGenreIndex& index,
    const Hit& seed,const NextTrackModel& model,Allowed allowed,bool allowRelated=false,
    const std::string& textQuery={},size_t limit=100)
{
    if(seed.path.empty()||seed.title.empty()||limit==0||index.prepared.size()!=catalog.size())return {};
    const auto seedGenres=genreCodes(seed.genre);
    const auto seedKey=key(seed.key),seedId=liveId(seed),seedArtist=NextTrackModel::artistId(seed);
    const auto folder=parentFolder(seed.path),query=genreFold(textQuery);
    const bool seedTempo=hasBpm(seed.bpm);
    if(seedKey.empty()&&!seedTempo)return {};
    std::vector<NextChoice> scored;scored.reserve(std::min<size_t>(catalog.size(),4096));
    for(size_t i=0;i<catalog.size();++i)
    {
        const auto& h=catalog[i];const auto& p=index.prepared[i];
        if(h.path.empty()||h.path==seed.path||p.id==seedId||!allowed(h)||model.recentlyPlayed(h,p.id))continue;
        if(!query.empty()&&p.artist.find(query)==std::string::npos&&p.title.find(query)==std::string::npos)continue;
        const bool tempoKnown=seedTempo&&hasBpm(h.bpm),keyKnown=!seedKey.empty()&&!p.key.empty();
        const double tempoPercent=tempoKnown?100.0*std::abs(h.bpm-seed.bpm)/seed.bpm:0.0;
        const bool tempoMatch=tempoKnown&&tempoPercent<=8.0;
        const bool harmony=keyKnown&&compatible(seedKey,p.key);
        if((tempoKnown&&!tempoMatch)||(keyKnown&&!harmony)||(!tempoMatch&&!harmony))continue;
        const bool complete=tempoMatch&&harmony;
        auto candidateGenres=p.genres;bool inferred=false;
        if(candidateGenres.empty()||std::all_of(candidateGenres.begin(),candidateGenres.end(),broadGenre))
        {
            const auto guess=index.estimatedArtistGenre(h.artist);
            if(!guess.empty()&&(candidateGenres.empty()||relatedGenre(candidateGenres,{guess})))
            {candidateGenres={guess};inferred=true;}
        }
        const bool exact=genreIntersects(seedGenres,candidateGenres);
        const bool related=!exact&&relatedGenre(seedGenres,candidateGenres);
        const bool context=(!seedArtist.empty()&&seedArtist==p.artist)||(!folder.empty()&&folder==p.folder);
        NextFit fit;
        if(exact)fit=complete?NextFit::exact:NextFit::partial;
        else if(allowRelated&&related&&complete)fit=NextFit::related;
        else if(complete&&(seedGenres.empty()||candidateGenres.empty())&&context)fit=NextFit::unknownGenre;
        else continue;
        const auto learned=model.bonus(seedArtist,p.artist);
        // Lower is better. Tier first; then tempo, exact key, genre confidence,
        // known release date, actual chart evidence and bounded learned preference.
        double score=(harmony?(seedKey==p.key?0.0:9.0):18.0)+(tempoMatch?tempoPercent*2.7:20.0)+(inferred?2.0:0.0);
        if(releaseConfidence(seed)>0&&releaseConfidence(h)>0)score+=std::min(9.0,0.7*std::abs(double(seed.year-h.year)));
        else score+=5.0;
        score+=h.rank>0&&h.rank<999999?std::min(5.0,std::log1p(double(h.rank))):5.0;
        score-=learned;
        scored.push_back({i,fit,score,tempoPercent,learned,tempoMatch,harmony,harmony&&seedKey==p.key,inferred});
    }
    std::sort(scored.begin(),scored.end(),[&](const NextChoice& a,const NextChoice& b){
        if(a.fit!=b.fit)return a.fit<b.fit;
        if(a.score!=b.score)return a.score<b.score;
        const auto& x=index.prepared[a.index];const auto& y=index.prepared[b.index];
        if(x.id!=y.id)return x.id<y.id;
        return catalog[a.index].path<catalog[b.index].path;
    });
    std::unordered_set<std::string> ids,paths;std::vector<NextChoice> out;
    for(const auto& row:scored)
    {
        const auto& h=catalog[row.index];const auto& id=index.prepared[row.index].id;
        if(ids.count(id)||paths.count(h.path))continue;
        ids.insert(id);paths.insert(h.path);out.push_back(row);
        if(out.size()>=limit)break;
    }
    return out;
}
}
