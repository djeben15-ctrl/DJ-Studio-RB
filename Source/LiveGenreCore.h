#pragma once
#include "SmartSetCore.h"
#include <unordered_map>

namespace rbsmart {
inline std::string genreFold(std::string s)
{
    // Accent-insensitive Spanish and common tag spellings.
    for(const auto& entry: std::initializer_list<std::pair<const char*,const char*>>{
        {"á","a"},{"é","e"},{"í","i"},{"ó","o"},{"ú","u"},{"ü","u"},{"ñ","n"},
        {"Á","a"},{"É","e"},{"Í","i"},{"Ó","o"},{"Ú","u"},{"Ü","u"},{"Ñ","n"}})
    {
        size_t pos=0;
        while((pos=s.find(entry.first,pos))!=std::string::npos){s.replace(pos,std::char_traits<char>::length(entry.first),entry.second);++pos;}
    }
    return normal(s);
}
inline std::string namedGenre(const std::string& s)
{
    const auto n=genreFold(s);
    static const std::unordered_map<std::string,std::string> aliases{
        {"reggaeton","reggaeton"},{"regueton","reggaeton"},{"reggaetton","reggaeton"},
        {"reggaetonoldschool","reggaeton"},{"reggaetonclasico","reggaeton"},{"reggaetonantiguo","reggaeton"},
        {"salsa","salsa"},{"salsaromantica","salsa"},{"salsadura","salsa"},
        {"cumbia","cumbia"},{"cumbiaperuana","cumbia"},{"cumbiaargentina","cumbia"},{"cumbiavillera","cumbia"},
        {"bachata","bachata"},{"merengue","merengue"},{"dembow","dembow"},
        {"huayno","huayno"},{"huaynoandino","huayno"},{"balada","balada"},{"baladas","balada"},
        {"rock","rock"},{"pop","pop"},{"latinpop","latinpop"},{"poplatino","latinpop"},
        {"hiphop","hiphop"},{"rap","rap"},{"trap","trap"},{"traplatino","traplatino"},{"latintrap","traplatino"},
        {"house","house"},{"deephouse","deephouse"},{"techhouse","techhouse"},{"techno","techno"},
        {"electronic","electronica"},{"electronica","electronica"},{"electronicmusic","electronica"},
        {"dance","dance"},{"disco","disco"},{"funk","funk"},{"soul","soul"},{"rnb","rb"},{"rb","rb"},{"rhythmandblues","rb"},
        {"jazz","jazz"},{"blues","blues"},{"metal","metal"},{"reggae","reggae"},{"kpop","kpop"},
        {"drumandbass","drumandbass"},{"dubstep","dubstep"},{"trance","trance"},
        {"musicaandina","andina"},{"andina","andina"},{"vallenato","vallenato"},{"tropical","tropical"},
        {"latin","latin"},{"latino","latin"},{"urbano","urbano"},{"latinurban","urbano"},{"urbanolatino","urbano"},
        {"country","country"},{"samba","samba"},{"forro","forro"},{"afrobeats","afrobeats"},
        {"3","dance"},{"4","disco"},{"5","funk"},{"7","hiphop"},{"8","jazz"},{"9","metal"},
        {"13","pop"},{"14","rb"},{"16","reggae"},{"17","rock"},{"18","techno"},{"0","blues"},{"12","other"}
    };
    auto it=aliases.find(n);
    return it==aliases.end()||it->second=="other"?std::string{}:it->second;
}
inline std::vector<std::string> genreCodes(const std::string& raw)
{
    std::vector<std::string> codes;
    std::string part;
    auto append=[&]{
        auto n=genreFold(part);auto known=namedGenre(part);part.clear();
        if(!known.empty())n=known;
        if(n.empty()||n=="unknown"||n=="desconocido"||n=="sinetiqueta"||n=="singenero"||
           n=="other"||n=="otros"||n=="various"||n=="varios"||n=="music"||n=="musica"||n=="mix"||
           std::all_of(n.begin(),n.end(),[](unsigned char c){return std::isdigit(c)!=0;}))return;
        if(std::find(codes.begin(),codes.end(),n)==codes.end())codes.push_back(std::move(n));
    };
    // Multi-genre labels may use commas, slashes, semicolons, or pipes.
    for(char c:raw){if(c==','||c=='/'||c==';'||c=='|'||c=='\n')append();else part+=c;}
    append();
    return codes;
}
inline std::string genreFromFolder(const std::string& path)
{
    // Only infer from explicitly recognised directory names, never from filename or BPM.
    auto end=path.find_last_of("/\\");
    if(end==std::string::npos)return {};
    while(end>0)
    {
        const auto start=path.find_last_of("/\\",end-1);
        const auto begin=start==std::string::npos?0:start+1;
        const auto segment=path.substr(begin,end-begin);
        auto code=namedGenre(segment);
        if(!code.empty()&&!std::all_of(segment.begin(),segment.end(),[](unsigned char c){return std::isdigit(c)!=0;}))
            return code;
        if(start==std::string::npos)break;
        end=start;
    }
    return {};
}
inline std::string liveId(const Hit& h)
{
    if(!h.path.empty()&&(h.artist.empty()||h.artist=="Artista sin etiqueta"))return "file:"+h.path;
    return setId(h);
}
struct LiveGenreIndex
{
    struct Row {size_t index;std::string id;};
    std::unordered_map<std::string,std::vector<Row>> buckets;
    void rebuild(const std::vector<Hit>& catalog)
    {
        buckets.clear();
        for(size_t i=0;i<catalog.size();++i)
        {
            const auto& h=catalog[i];
            const auto id=liveId(h);
            for(const auto& genre:genreCodes(h.genre))buckets[genre].push_back({i,id});
        }
    }
    template<class Allowed>
    std::vector<Hit> recommend(const std::vector<Hit>& catalog,const Hit& seed,Allowed allowed,size_t limit=60)const
    {
        std::vector<Hit> out;
        const auto genres=genreCodes(seed.genre);
        if(genres.empty()||seed.title.empty()||limit==0)return out;
        const auto seedId=liveId(seed);const auto seedKey=key(seed.key);
        std::unordered_set<size_t> visited;
        std::vector<std::pair<double,size_t>> scored;
        for(const auto& genre:genres)
        {
            const auto bucket=buckets.find(genre);
            if(bucket==buckets.end())continue;
            for(const auto& row:bucket->second)
            {
                if(row.index>=catalog.size()||!visited.insert(row.index).second)continue;
                const auto& h=catalog[row.index];
                if(row.id==seedId||(!seed.path.empty()&&h.path==seed.path)||!allowed(h))continue;
                // A local playable match first; within each group, harmony and BPM
                // take precedence over charts. Missing musical facts are not invented.
                double cost=h.path.empty()?200.0:0.0;
                if(!seedKey.empty()){auto k=key(h.key);cost+=k.empty()?45.0:(k==seedKey?0.0:(compatible(seedKey,k)?5.0:65.0));}
                if(hasBpm(seed.bpm))cost+=hasBpm(h.bpm)?std::min(70.0,std::abs(seed.bpm-h.bpm)*2.0):40.0;
                if(releaseConfidence(seed)>0&&releaseConfidence(h)>0)cost+=std::min(10.0,double(std::abs(seed.year-h.year)));
                cost+=(h.rank>0&&h.rank<999999)?std::min(10.0,std::log1p(double(h.rank))):10.0;
                scored.emplace_back(cost,row.index);
            }
        }
        std::sort(scored.begin(),scored.end());
        std::unordered_set<std::string> ids,paths;
        for(const auto& entry:scored)
        {
            const auto& h=catalog[entry.second];const auto id=liveId(h);
            if(ids.count(id)||(!h.path.empty()&&paths.count(h.path)))continue;
            ids.insert(id);if(!h.path.empty())paths.insert(h.path);
            out.push_back(h);if(out.size()>=limit)break;
        }
        return out;
    }
};
}
