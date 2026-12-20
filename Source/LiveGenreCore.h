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
        {"reggaetonoldschool","reggaeton"},{"reggaetonclasico","reggaeton"},{"reggaetonantiguo","reggaeton"},{"reggaetonold","reggaeton"},{"reguetonclasico","reggaeton"},{"reggaetonlatino","reggaeton"},
        {"salsa","salsa"},{"salsaromantica","salsa"},{"salsadura","salsa"},{"salsacubana","salsa"},{"salsaclasica","salsa"},{"salsabrava","salsa"},{"salsachoke","salsachoke"},
        {"cumbia","cumbia"},{"cumbiaperuana","cumbia"},{"cumbiaargentina","cumbia"},{"cumbiavillera","cumbia"},{"chicha","cumbia"},{"cumbiasonidera","cumbia"},{"cumbiatropical","cumbia"},{"cumbianortena","cumbia"},{"tecnocumbia","cumbia"},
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
        {"latin","latin"},{"latino","latin"},{"urbano","urbano"},{"latinurban","urbano"},{"urbanolatino","urbano"},{"latinourbano","urbano"},{"urbanlatin","urbano"},{"musicaurbana","urbano"},{"urbana","urbano"},{"latinmusic","latin"},{"musicalatina","latin"},{"latina","latin"},{"latinotropical","tropical"},{"latintropical","tropical"},
        {"country","country"},{"samba","samba"},{"forro","forro"},{"afrobeats","afrobeats"},
        {"3","dance"},{"4","disco"},{"5","funk"},{"7","hiphop"},{"8","jazz"},{"9","metal"},
        {"13","pop"},{"14","rb"},{"16","reggae"},{"17","rock"},{"18","techno"},{"0","blues"},{"12","other"},{"86","latin"},{"142","merengue"},{"143","salsa"}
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
inline std::string genreFamily(const std::string& code)
{
    if(code=="reggaeton"||code=="dembow"||code=="traplatino"||code=="urbano")return "urbano";
    if(code=="salsa"||code=="salsachoke"||code=="cumbia"||code=="bachata"||code=="merengue"||code=="vallenato"||code=="tropical")return "tropical";
    if(code=="house"||code=="deephouse"||code=="techhouse"||code=="techno"||code=="trance"||code=="electronica"||code=="dubstep"||code=="drumandbass")return "electronica";
    if(code=="huayno"||code=="andina")return "andina";
    return code;
}
inline bool broadGenre(const std::string& g)
{return g=="latin"||g=="urbano"||g=="tropical"||g=="electronica"||g=="andina";}
inline bool latinGenre(const std::string& code)
{
    const auto f=genreFamily(code);return code=="latin"||code=="latinpop"||f=="urbano"||f=="tropical"||f=="andina"||code=="samba"||code=="forro";
}
inline bool relatedGenre(const std::vector<std::string>& a,const std::vector<std::string>& b)
{
    for(const auto& x:a)for(const auto& y:b)
        if(x==y||genreFamily(x)==genreFamily(y)||(x=="latin"&&latinGenre(y))||(y=="latin"&&latinGenre(x)))return true;
    return false;
}
inline std::string folderSegmentGenre(const std::string& segment)
{
    auto exact=namedGenre(segment);
    if(!exact.empty()&&!std::all_of(segment.begin(),segment.end(),[](unsigned char c){return std::isdigit(c)!=0;}))return exact;
    // Split on separators/digits, so 01 - REGGAETON 2000-2010 and SALSA MIX match.
    // Avoid guessing when the directory explicitly names several different genres.
    std::string word;std::vector<std::string> found;
    auto append=[&]{
        auto g=namedGenre(word);word.clear();
        if(!g.empty()&&g!="latin"&&g!="urbano"&&g!="tropical"&&g!="electronica"&&g!="andina"&&
           std::find(found.begin(),found.end(),g)==found.end())found.push_back(g);
    };
    for(unsigned char ch:segment){if(std::isalpha(ch)||ch>=128)word+=static_cast<char>(ch);else append();}append();
    return found.size()==1?found.front():std::string{};
}
inline std::string genreFromFolder(const std::string& path)
{
    auto end=path.find_last_of("/\\");
    if(end==std::string::npos)return {};
    while(end>0)
    {
        const auto start=path.find_last_of("/\\",end-1);
        const auto begin=start==std::string::npos?0:start+1;
        auto code=folderSegmentGenre(path.substr(begin,end-begin));
        if(!code.empty())return code;
        if(start==std::string::npos)break;
        end=start;
    }
    return {};
}
inline std::string parentFolder(const std::string& path)
{
    auto p=path.find_last_of("/\\");return p==std::string::npos?std::string{}:path.substr(0,p);
}
inline void improveFolderGenre(Hit& h)
{
    if(h.path.empty()||h.genreOrigin=="manual")return;
    const auto folder=genreFromFolder(h.path);if(folder.empty())return;
    auto codes=genreCodes(h.genre);
    if(codes.empty()||(std::all_of(codes.begin(),codes.end(),broadGenre)&&relatedGenre(codes,{folder})&&!broadGenre(folder)))
    {h.genre=folder;h.genreOrigin="folder";}
}
inline bool technicalDjPrefix(const std::string& text)
{
    auto s=genreFold(text);
    if(s.size()>3&&s.substr(s.size()-3)=="bpm")s.resize(s.size()-3);
    if(s.empty()||s.size()>3||!std::all_of(s.begin(),s.end(),[](unsigned char ch){return std::isdigit(ch)!=0;}))return false;
    // Pure leading sequence numbers and BPM fields, not artists such as 50 Cent.
    return true;
}
struct DjFileName {std::string artist,title;};
inline DjFileName parseDjFileName(std::string raw)
{
    raw=trim(raw);
    std::vector<std::string> tokens;
    size_t from=0;
    while(true)
    {
        auto split=raw.find(" - ",from);
        if(split==std::string::npos){tokens.push_back(trim(raw.substr(from)));break;}
        tokens.push_back(trim(raw.substr(from,split-from)));from=split+3;
    }
    size_t start=0;
    while(start+2<tokens.size()&&technicalDjPrefix(tokens[start]))++start;
    if(start+1>=tokens.size()||tokens[start].empty())return {"",raw};
    DjFileName parsed{tokens[start],tokens[start+1]};
    for(size_t i=start+2;i<tokens.size();++i)parsed.title+=" - "+tokens[i];
    return parsed;
}
inline bool correctIdentity(const std::string& filename,std::string& artist,std::string& title)
{
    const auto parsed=parseDjFileName(filename);
    if(parsed.artist.empty())return false;
    bool changed=false;
    if(artist.empty()||normal(artist)=="artistasinetiqueta"||technicalDjPrefix(artist))
    {artist=parsed.artist;changed=true;}
    if(title.empty()||normal(title)==normal(filename))
    {title=parsed.title;changed=true;}
    return changed;
}
inline std::string liveId(const Hit& h)
{
    if(!h.path.empty()&&(h.artist.empty()||h.artist=="Artista sin etiqueta"))return "file:"+h.path;
    return setId(h);
}
enum class LiveMatch { exact, artist, related, folder, musical, library, none };
struct LiveResults { std::vector<Hit> hits; LiveMatch match=LiveMatch::none; };
struct LiveGenreIndex
{
    struct Row {size_t index;std::string id;};
    std::unordered_map<std::string,std::vector<Row>> buckets;
    std::unordered_map<std::string,std::string> artistGuess;
    struct Prepared {std::string id,artist,title,key,folder;std::vector<std::string> genres;};
    std::vector<Prepared> prepared;
    void rebuild(const std::vector<Hit>& catalog)
    {
        buckets.clear();artistGuess.clear();prepared.clear();prepared.reserve(catalog.size());
        std::unordered_map<std::string,std::unordered_map<std::string,int>> votes;
        std::unordered_set<std::string> voted;
        for(size_t i=0;i<catalog.size();++i)
        {
            const auto& h=catalog[i];
            const auto id=liveId(h);
            const auto codes=genreCodes(h.genre);
            prepared.push_back({id,genreFold(h.artist),genreFold(h.title),key(h.key),parentFolder(h.path),codes});
            for(const auto& genre:codes)buckets[genre].push_back({i,id});
            const auto artist=normal(h.artist);
            if(codes.size()==1&&!broadGenre(codes[0])&&!namedGenre(codes[0]).empty()&&!artist.empty()&&artist!="artistasinetiqueta"&&!technicalDjPrefix(h.artist)&&voted.insert(id).second)++votes[artist][codes[0]];
        }
        for(const auto& artist:votes)
        {
            int total=0,best=0;std::string winner;
            for(const auto& genre:artist.second){total+=genre.second;if(genre.second>best){best=genre.second;winner=genre.first;}}
            if(best>=3&&best*5>=total*4)artistGuess.emplace(artist.first,winner);
        }
    }
    std::string estimatedArtistGenre(const std::string& artist)const
    {
        const auto it=artistGuess.find(normal(artist));return it==artistGuess.end()?std::string{}:it->second;
    }
    template<class Allowed>
    std::vector<Hit> recommend(const std::vector<Hit>& catalog,const Hit& seed,Allowed allowed,size_t limit=60)const
    {
        std::vector<Hit> out;
        const auto genres=genreCodes(seed.genre);
        if(genres.empty()||limit==0||prepared.size()!=catalog.size())return out;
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
                if(!seedKey.empty()){const auto& k=prepared[row.index].key;cost+=k.empty()?45.0:(k==seedKey?0.0:(compatible(seedKey,k)?5.0:65.0));}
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
            const auto& h=catalog[entry.second];const auto& id=prepared[entry.second].id;
            if(ids.count(id)||(!h.path.empty()&&paths.count(h.path)))continue;
            ids.insert(id);if(!h.path.empty())paths.insert(h.path);
            out.push_back(h);if(out.size()>=limit)break;
        }
        return out;
    }
    template<class Allowed>
    LiveResults adaptive(const std::vector<Hit>& catalog,const Hit& seed,Allowed allowed,bool alternatives=true,size_t limit=60)const
    {
        auto exact=recommend(catalog,seed,allowed,limit);
        if(!exact.empty())return {std::move(exact),LiveMatch::exact};
        if(limit==0||prepared.size()!=catalog.size())return {};
        const auto seedId=liveId(seed),seedKey=key(seed.key),folder=parentFolder(seed.path);
        const auto genres=genreCodes(seed.genre);
        std::vector<std::pair<double,size_t>> textMatches, sameArtist, related, sameFolder, musical, library;
        const auto artistQuery=genreFold(seed.artist);
        const auto manualQuery=seed.genreOrigin=="manual"?genreFold(seed.genre):std::string{};
        for(size_t n=0;n<catalog.size();++n)
        {
            const auto& h=catalog[n];const auto& info=prepared[n];
            if(!allowed(h)||(!seed.title.empty()&&info.id==seedId)||(!seed.path.empty()&&h.path==seed.path))continue;
            const auto& hkey=info.key;
            const bool harmonic=!seedKey.empty()&&!hkey.empty()&&compatible(seedKey,hkey);
            const bool tempoKnown=hasBpm(seed.bpm)&&hasBpm(h.bpm);
            const double gap=tempoKnown?std::abs(seed.bpm-h.bpm):999.0;
            const bool nearTempo=tempoKnown&&gap<=8.0;
            double cost=h.path.empty()?200.0:0.0;
            if(!seedKey.empty())cost+=hkey.empty()?45.0:(hkey==seedKey?0.0:(harmonic?5.0:65.0));
            if(hasBpm(seed.bpm))cost+=tempoKnown?std::min(70.0,gap*2.0):40.0;
            cost+=(h.rank>0&&h.rank<999999)?std::min(10.0,std::log1p(double(h.rank))):10.0;
            if(!artistQuery.empty()&&info.artist==artistQuery)cost-=6.0;
            const auto& candidateArtist=info.artist;
            if(manualQuery.size()>=2&&(candidateArtist.find(manualQuery)!=std::string::npos||info.title.find(manualQuery)!=std::string::npos))textMatches.emplace_back(cost,n);
            if(!artistQuery.empty()&&artistQuery!="artistasinetiqueta"&&!technicalDjPrefix(seed.artist)&&candidateArtist==artistQuery)sameArtist.emplace_back(cost,n);
            const auto& hc=info.genres;
            const bool isRelated=relatedGenre(genres,hc);
            if(isRelated)related.emplace_back(cost,n);
            const bool inFolder=!folder.empty()&&!h.path.empty()&&info.folder==folder;
            // Same-folder unknown tags can help DJ libraries, but are not called exact genre.
            if(inFolder&&(hc.empty()||genres.empty()||isRelated))sameFolder.emplace_back(cost,n);
            if(harmonic||nearTempo)musical.emplace_back(cost,n);
            if(!h.path.empty())library.emplace_back(cost,n);
        }
        auto collect=[&](std::vector<std::pair<double,size_t>>& scored,LiveMatch match){
            LiveResults result;result.match=match;std::sort(scored.begin(),scored.end());
            std::unordered_set<std::string> ids,paths;
            for(const auto& pair:scored)
            {
                const auto& h=catalog[pair.second];const auto& id=prepared[pair.second].id;
                if(ids.count(id)||(!h.path.empty()&&paths.count(h.path)))continue;
                ids.insert(id);if(!h.path.empty())paths.insert(h.path);
                result.hits.push_back(h);if(result.hits.size()>=limit)break;
            }
            return result;
        };
        // An explicit text query such as "Daddy" must not be treated exclusively as a genre.
        if(!textMatches.empty())return collect(textMatches,LiveMatch::artist);
        if(!alternatives)return {};
        if(!related.empty())return collect(related,LiveMatch::related);
        if(!sameArtist.empty())return collect(sameArtist,LiveMatch::artist);
        if(!sameFolder.empty())return collect(sameFolder,LiveMatch::folder);
        if(!musical.empty())return collect(musical,LiveMatch::musical);
        if(!library.empty())return collect(library,LiveMatch::library);
        return {};
    }
};
}

