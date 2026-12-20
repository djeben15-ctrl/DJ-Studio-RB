#pragma once
#include "SmartMixCore.h"
#include <limits>
#include <unordered_map>

namespace rbsmart {
struct SetCandidate { Hit hit; std::string id, genreCode; };
inline std::string setId(const Hit& h) {return normal(h.artist)+"|"+normal(h.title);}
inline bool hasBpm(double bpm){return std::isfinite(bpm)&&bpm>=40&&bpm<=300;}
inline std::vector<SetCandidate> setPool(const std::vector<Hit>& hits)
{
    std::vector<SetCandidate> pool;pool.reserve(hits.size());
    std::unordered_map<std::string,size_t> ids;
    for(auto h:hits)
    {
        if(h.title.empty())continue;
        h.key=key(h.key);
        const auto id=setId(h);
        const auto it=ids.emplace(id,pool.size());
        if(it.second)pool.push_back({std::move(h),id,{}});
        else
        {
            auto& current=pool[it.first->second].hit;
            enrichRanking(current,h);
            if(current.genre.empty())current.genre=h.genre;
            if(h.rank>0&&(current.rank<=0||h.rank<current.rank))
            {current.rank=h.rank;current.source=h.source;current.market=h.market;current.period=h.period;current.chartYear=h.chartYear;}
        }
    }
    for(auto& c:pool)c.genreCode=normal(c.hit.genre);
    return pool;
}
struct SetOptions
{
    int firstYear=0,lastYear=0;
    std::string genre;
    double maxBpmGap=6;
    bool strict=true,localOnly=true;
};
struct Transition
{
    bool bpmKnown=false,keyKnown=false,harmonic=false,genreChange=false;
    double bpmGap=0;
    bool smooth(double limit)const{return bpmKnown&&keyKnown&&harmonic&&bpmGap<=limit;}
};
inline Transition transition(const Hit& a,const Hit& b)
{
    Transition t;
    t.bpmKnown=hasBpm(a.bpm)&&hasBpm(b.bpm);
    if(t.bpmKnown)t.bpmGap=std::abs(a.bpm-b.bpm);
    t.keyKnown=!a.key.empty()&&!b.key.empty();
    t.harmonic=t.keyKnown&&compatible(a.key,b.key);
    t.genreChange=!a.genre.empty()&&!b.genre.empty()&&normal(a.genre)!=normal(b.genre);
    return t;
}
inline bool matchesSet(const SetCandidate& c,const SetOptions& o,const std::string& genreCode)
{
    const auto& h=c.hit;
    if(o.localOnly&&h.path.empty())return false;
    if(!genreCode.empty()&&c.genreCode.find(genreCode)==std::string::npos)return false;
    if((o.firstYear||o.lastYear)&&(releaseConfidence(h)==0||(o.firstYear&&h.year<o.firstYear)||(o.lastYear&&h.year>o.lastYear)))return false;
    return true;
}
inline double setCost(const Hit* previous,const Hit& h,const SetOptions& o)
{
    // Rank is only a secondary signal: transition quality wins.
    double score=(h.rank>0&&h.rank<999999)?std::min(15.0,std::log1p(static_cast<double>(h.rank))*2):16.0;
    if(!previous)return score+(!hasBpm(h.bpm)?30:0)+(h.key.empty()?30:0);
    const auto t=transition(*previous,h);
    if(o.strict&&!t.smooth(o.maxBpmGap))return std::numeric_limits<double>::infinity();
    score+=t.bpmKnown?(t.bpmGap*2+(t.bpmGap>o.maxBpmGap?30:0)):48;
    score+=t.keyKnown?(t.harmonic?(previous->key==h.key?0:5):55):50;
    if(t.genreChange)score+=10;
    if(normal(previous->artist)==normal(h.artist))score+=7;
    return score;
}
inline std::vector<size_t> setSuggestions(const std::vector<SetCandidate>& pool,const std::vector<Hit>& sequence,const SetOptions& o,size_t limit=30)
{
    std::unordered_set<std::string> used,paths;
    for(const auto& h:sequence){used.insert(setId(h));if(!h.path.empty())paths.insert(h.path);}
    const Hit* previous=sequence.empty()?nullptr:&sequence.back();
    const auto genreCode=normal(o.genre);
    std::vector<std::pair<double,size_t>> scores;scores.reserve(pool.size());
    for(size_t i=0;i<pool.size();++i)
    {
        const auto& c=pool[i];
        if(used.count(c.id)||(!c.hit.path.empty()&&paths.count(c.hit.path))||!matchesSet(c,o,genreCode))continue;
        // A strict first song must have enough facts to compare the next one.
        if(!previous&&o.strict&&(!hasBpm(c.hit.bpm)||c.hit.key.empty()))continue;
        double s=setCost(previous,c.hit,o);
        if(std::isfinite(s))scores.emplace_back(s,i);
    }
    limit=std::min(limit,scores.size());
    std::partial_sort(scores.begin(),scores.begin()+limit,scores.end());
    std::vector<size_t> out;out.reserve(limit);
    for(size_t i=0;i<limit;++i)out.push_back(scores[i].second);
    return out;
}
// Search a real intermediate track whose two transitions meet the chosen BPM
// and Camelot limits. Do not silently invent a bridge or change the target.
inline size_t findBridge(const std::vector<SetCandidate>& pool,const std::vector<Hit>& sequence,const Hit& target,const SetOptions& o)
{
    if(sequence.empty())return pool.size();
    auto strict=o;strict.strict=true;
    auto usedSequence=sequence;usedSequence.push_back(target);
    std::unordered_set<std::string> used,paths;
    for(const auto& h:usedSequence){used.insert(setId(h));if(!h.path.empty())paths.insert(h.path);}
    const auto genreCode=normal(o.genre);double best=std::numeric_limits<double>::infinity();size_t found=pool.size();
    for(size_t i=0;i<pool.size();++i)
    {
        const auto& c=pool[i];
        if(used.count(c.id)||(!c.hit.path.empty()&&paths.count(c.hit.path))||!matchesSet(c,o,genreCode))continue;
        const auto a=setCost(&sequence.back(),c.hit,strict),b=setCost(&c.hit,target,strict);
        if(a+b<best){best=a+b;found=i;}
    }
    return found;
}
inline size_t targetTracks(int minutes,double plannedMinutes)
{
    if(!std::isfinite(plannedMinutes)||plannedMinutes<0.5||minutes<=0)return 0;
    return static_cast<size_t>(std::min(240.0,std::ceil(minutes/plannedMinutes)));
}
inline void completeSet(const std::vector<SetCandidate>& pool,std::vector<Hit>& sequence,const SetOptions& o,size_t target)
{
    target=std::min<size_t>(target,240);
    while(sequence.size()<target)
    {
        auto next=setSuggestions(pool,sequence,o,1);
        if(next.empty())break;
        sequence.push_back(pool[next.front()].hit);
    }
}
}
