#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>
#include <initializer_list>
#include <unordered_set>

namespace rbsmart
{
struct Hit
{
    std::string artist, title, key, genre, path, yearKind, revision, source, market, period, genreOrigin;
    int year = 0, rank = 0, chartYear = 0;
    double bpm = 0;
};

inline std::string trim(std::string s)
{
    auto b = s.find_first_not_of(" \r\n\t");
    if (b == std::string::npos) return {};
    return s.substr(b, s.find_last_not_of(" \r\n\t") - b + 1);
}
inline std::string lower(std::string s)
{
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
inline std::string normal(std::string s)
{
    s = lower(s);
    std::string out;
    for (unsigned char c : s) if (std::isalnum(c) || c >= 128) out += static_cast<char>(c);
    return out;
}
inline std::string camelot(int note, bool minor)
{
    static const int major[] = {8,3,10,5,12,7,2,9,4,11,6,1};
    static const int min[]   = {5,12,7,2,9,4,11,6,1,8,3,10};
    if (note < 0 || note > 11) return {};
    return std::to_string(minor ? min[note] : major[note]) + (minor ? "A" : "B");
}
inline std::string key(std::string s)
{
    s = lower(trim(s));
    if (s.empty()) return {};
    // Camelot codes are accepted as-is, including lowercase and surrounding spaces.
    if (std::isdigit(static_cast<unsigned char>(s[0])) && s.size() >= 2)
    {
        auto mode = s.back();
        auto n = std::atoi(s.c_str());
        if (n >= 1 && n <= 12 && (mode == 'a' || mode == 'b')
            && s == std::to_string(n) + mode)
            return std::to_string(n) + static_cast<char>(std::toupper(mode));
        return {};
    }
    // C, C#, Db, C minor, Cm, etc. Reject ambiguous/multiple keys.
    if (s[0] < 'a' || s[0] > 'g') return {};
    static const int notes[] = {9,11,0,2,4,5,7};
    int n = notes[s[0] - 'a'], i = 1;
    if (s.size() > 1 && s[1] == '#') { n++; i++; }
    else if (s.size() > 1 && s[1] == 'b') { n--; i++; }
    auto mode = trim(s.substr(static_cast<size_t>(i)));
    if (!mode.empty() && mode != "m" && mode != "min" && mode != "minor"
        && mode != "maj" && mode != "major") return {};
    return camelot((n + 12) % 12, mode == "m" || mode == "min" || mode == "minor");
}
inline bool compatible(const std::string& a, const std::string& b)
{
    if (a.empty() || b.empty()) return false;
    if (a == b) return true;
    const int x = std::atoi(a.c_str()), y = std::atoi(b.c_str());
    return (x == y && a.back() != b.back()) ||
        (a.back() == b.back() && (std::abs(x-y) == 1 || std::abs(x-y) == 11));
}
inline std::vector<std::vector<std::string>> csv(const std::string& text)
{
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool quoted = false;
    for (size_t i=0; i<text.size(); ++i)
    {
        char c = text[i];
        if (c == '"')
        {
            if (quoted && i+1 < text.size() && text[i+1] == '"') { field += '"'; ++i; }
            else if (quoted || field.empty()) quoted = !quoted;
            else field += c;
        }
        else if (!quoted && (c == ',' || c == '\n'))
        {
            row.push_back(trim(field)); field.clear();
            if (c == '\n') { rows.push_back(std::move(row)); row.clear(); }
        }
        else if (c != '\r') field += c;
    }
    if (quoted) return {}; // invalid/incomplete download
    if (!field.empty() || !row.empty()) { row.push_back(trim(field)); rows.push_back(std::move(row)); }
    return rows;
}
inline std::vector<Hit> parseCatalog(const std::string& text, bool remote = false)
{
    auto rows = csv(text);
    if (rows.empty()) return {};
    auto header = rows.front();
    if (!header.empty() && header[0].compare(0,3,"\xef\xbb\xbf")==0) header[0].erase(0,3);
    for (auto& h : header) h = lower(h);
    auto index = [&](const std::string& h){
        auto it=std::find(header.begin(),header.end(),h);
        return it == header.end() ? -1 : static_cast<int>(it-header.begin());
    };
    const bool chart = index("song") >= 0 && index("date") >= 0 && index("weeks_at_number_one") >= 0;
    auto artist = index("artist"), title = index(chart ? "song" : "title");
    auto year = index(chart ? "date" : "year"), k = index(chart ? "simplified_key" : "key");
    auto bpm = index("bpm"), rank = index("rank"), genre = index(chart ? "cdr_genre" : "genre");
    auto path = index("path"), kind = index("year_kind"), revision = index("revision"), genreOrigin=index("genre_origin");
    auto source = index("chart_source"), market=index("chart_market"), period=index("chart_period"), chartYear=index("chart_year");
    if (artist < 0 || title < 0 || year < 0 || k < 0 || (!chart && rank < 0)) return {};
    std::vector<Hit> out;
    for (size_t i=1; i<rows.size(); ++i)
    {
        const auto& r = rows[i];
        auto get=[&](int j){return j >= 0 && static_cast<size_t>(j)<r.size()?r[static_cast<size_t>(j)]:std::string{};};
        Hit h;
        h.artist=get(artist); h.title=get(title); h.key=key(get(k)); h.genre=get(genre); h.genreOrigin=get(genreOrigin);
        h.year=std::atoi(get(year).c_str()); h.bpm=std::atof(get(bpm).c_str());
        h.rank=chart?1:std::atoi(get(rank).c_str());
        // Do not let an Internet catalog set a path on this machine.
        h.path=remote?std::string{}:get(path);
        const auto declared=get(kind);
        h.yearKind=chart||declared=="chart"?"chart":
            (declared=="musicbrainz"?"musicbrainz":(declared=="release"?"release":
            (declared=="library"?"library":(declared=="reported"?"reported":"unknown"))));
        h.revision=remote?std::string{}:get(revision);
        h.source=chart?"Billboard":get(source); h.market=get(market);h.period=get(period);
        h.chartYear=std::atoi(get(chartYear).c_str());
        if(h.yearKind=="chart"&&h.chartYear==0)h.chartYear=h.year;
        if (((h.year>=1900 && h.year<=2100)||((h.yearKind=="library"||h.source=="Spotify"||h.source=="Shazam")&&h.year==0)) && h.rank>0 && !h.artist.empty() && !h.title.empty())
            out.push_back(std::move(h));
    }
    return out;
}
inline std::string quote(const std::string& s)
{
    std::string out="\"";
    for(char c:s) { if(c=='"') out+='"'; out+=c; }
    return out+'"';
}
inline std::string serialize(const std::vector<Hit>& hits)
{
    std::string s="artist,title,year,key,bpm,rank,genre,path,year_kind,revision,chart_source,chart_market,chart_period,chart_year,genre_origin\n";
    for(const auto& h:hits)
        s+=quote(h.artist)+","+quote(h.title)+","+std::to_string(h.year)+","+quote(h.key)+","+
          std::to_string(h.bpm)+","+std::to_string(h.rank)+","+quote(h.genre)+","+quote(h.path)+","+quote(h.yearKind)+","+quote(h.revision)+","+quote(h.source)+","+quote(h.market)+","+quote(h.period)+","+std::to_string(h.chartYear)+","+quote(h.genreOrigin)+"\n";
    return s;
}
// Chart period is separate from release date. Read an ISO date only; never guess
// the chart year from file creation time or the current date.
inline std::string chartPeriod(const std::string& s)
{
    for(size_t i=0;i+10<=s.size();++i)
    {
        auto v=s.substr(i,10);
        if(v[4]!='-'||v[7]!='-')continue;
        bool digits=true;
        for(size_t j=0;j<10;++j)if(j!=4&&j!=7&&!std::isdigit(static_cast<unsigned char>(v[j])))digits=false;
        if(!digits)continue;
        const int y=std::atoi(v.c_str()),m=std::atoi(v.c_str()+5),d=std::atoi(v.c_str()+8);
        if(y>=1900&&y<=2100&&m>=1&&m<=12&&d>=1&&d<=31)return v;
    }
    return {};
}
inline int knownYear(const std::string& value)
{
    const auto s=trim(value);
    if(s.size()==4&&std::all_of(s.begin(),s.end(),[](unsigned char x){return std::isdigit(x)!=0;}))
    {int y=std::atoi(s.c_str());return y>=1900&&y<=2100?y:0;}
    auto period=chartPeriod(s);return period.empty()?0:std::atoi(period.c_str());
}
inline std::vector<Hit> parseRanking(const std::string& content,const std::string& source,
                                     const std::string& market,const std::string& filename)
{
    if(source!="Spotify"&&source!="Shazam")return {};
    auto data=csv(content);
    if(data.empty())return {};
    int rank=-1,artist=-1,title=-1,keyCol=-1,bpm=-1,date=-1,release=-1,genreCol=-1;size_t first=0;
    for(;first<data.size()&&first<8;++first)
    {
        auto h=data[first];
        if(!h.empty()&&h[0].compare(0,3,"\xef\xbb\xbf")==0)h[0].erase(0,3);
        for(auto& name:h)name=normal(name);
        auto find=[&](std::initializer_list<const char*> names){
            for(auto name:names){auto it=std::find(h.begin(),h.end(),name);if(it!=h.end())return static_cast<int>(it-h.begin());}
            return -1;
        };
        rank=find({"rank","position","ranking","chartposition","posicion"});
        artist=find({"artistnames","artistname","artist","artists","artista","interprete"});
        title=find({"trackname","songname","title","tracktitle","track","song","titulo","cancion"});
        keyCol=find({"key","tonality","camelot","musicalkey"});
        bpm=find({"bpm","tempo"});
        genreCol=find({"genre","genres","genero","style"});
        date=find({"chartdate","chartperiod","date","chartyear","yearofchart"});
        release=find({"originalreleaseyear","originalreleasedate","releasedyear","releaseyear","releasedate","yearofrelease"});
        if(rank>=0&&artist>=0&&title>=0)break;
    }
    if(first>=data.size()||first>=8||rank<0||artist<0||title<0)return {};
    std::vector<Hit> out;
    const auto fileDate=chartPeriod(filename);
    for(size_t i=first+1;i<data.size();++i)
    {
        const auto& row=data[i];
        auto get=[&](int j){return j>=0&&static_cast<size_t>(j)<row.size()?trim(row[j]):std::string{};};
        auto rankText=get(rank);
        if(rankText.empty()||rankText.size()>5||!std::all_of(rankText.begin(),rankText.end(),[](unsigned char ch){return std::isdigit(ch)!=0;}))continue;
        Hit h;h.rank=std::atoi(rankText.c_str());h.artist=get(artist);h.title=get(title);
        if(h.rank<=0||h.artist.empty()||h.title.empty())continue;
        h.source=source;h.market=market;
        auto dateText=get(date);h.period=chartPeriod(dateText);
        if(h.period.empty())h.period=fileDate;
        auto y=knownYear(get(release));h.yearKind=y>0?"release":"chart";
        h.year=y>0?y:knownYear(dateText);
        if(h.year==0&&!h.period.empty())h.year=knownYear(h.period);
        h.chartYear=knownYear(dateText);if(h.chartYear==0&&!h.period.empty())h.chartYear=knownYear(h.period);
        h.key=key(get(keyCol));h.bpm=std::atof(get(bpm).c_str());h.genre=get(genreCol);
        if(h.bpm<40||h.bpm>300)h.bpm=0;
        out.push_back(std::move(h));
    }
    return out;
}
// Copy only missing musical facts from an exact artist/title match. No guessing;
// a chart date never becomes the release date just because the song is old.
// Keep chart years separate from release facts. A file tag or a dataset's
// release_year is declared metadata, not an independently verified first release.
inline int releaseConfidence(const Hit& h)
{
    if(h.year<1900||h.year>2100)return 0;
    if(h.yearKind=="musicbrainz")return 4;
    if(h.yearKind=="release")return 3;
    if(h.yearKind=="reported")return 2;
    if(h.yearKind=="library")return 1;
    return 0;
}
inline void enrichRanking(Hit& ranking,const Hit& known)
{
    if(normal(ranking.artist)!=normal(known.artist)||normal(ranking.title)!=normal(known.title))return;
    if(ranking.key.empty())ranking.key=known.key;
    auto genreTrust=[](const Hit& h){return h.genre.empty()?0:(h.genreOrigin=="tag"?3:(h.genreOrigin=="folder"?2:1));};
    if(genreTrust(known)>genreTrust(ranking)){ranking.genre=known.genre;ranking.genreOrigin=known.genreOrigin;}
    if(ranking.bpm<=0)ranking.bpm=known.bpm;
    if(ranking.path.empty()&&!known.path.empty())ranking.path=known.path;
    if(releaseConfidence(known)>releaseConfidence(ranking))
    {ranking.year=known.year;ranking.yearKind=known.yearKind;}
}
inline bool matchesFile(const Hit& h, const std::string& name)
{
    auto f=normal(name), a=normal(h.artist), t=normal(h.title);
    return !a.empty() && !t.empty() && (f==a+t || f==t+a);
}
// Tonal filtering is independent of the date filter.
enum class TonalFilter { any, exact, harmonic };
inline bool tonalMatches(TonalFilter filter,const std::string& tonic,const std::string& candidate)
{
    if(filter==TonalFilter::any)return true;
    if(tonic.empty()||candidate.empty())return false;
    return filter==TonalFilter::harmonic?compatible(tonic,candidate):tonic==candidate;
}
// Filter and deduplicate only matching candidates. Avoid quadratic scans and
// repeated normalization of the reference for large imported chart histories.
template<class Predicate>
inline std::vector<Hit> recommendFiltered(const std::vector<Hit>& hits, int year, const std::string& tonic,
                                  double bpm, TonalFilter tonal, const std::string& artist,
                                  const std::string& title, int yearTolerance, Predicate allowed)
{
    std::vector<Hit> out;
    const bool anyYear=yearTolerance<0;
    if ((!anyYear&&(year<1900||year>2100)) || (tonal!=TonalFilter::any&&tonic.empty())) return out;
    const auto current=normal(artist)+"|"+normal(title);
    std::unordered_set<std::string> seen;
    for(const auto& h:hits)
    {
        if((!anyYear&&(h.year<=0||std::abs(h.year-year)>yearTolerance)) || !tonalMatches(tonal,tonic,h.key) || !allowed(h)) continue;
        auto id=normal(h.artist)+"|"+normal(h.title);
        if(id==current || !seen.insert(std::move(id)).second) continue;
        out.push_back(h);
    }
    auto diff=[bpm](const Hit& h){return bpm>0 && h.bpm>0?std::abs(h.bpm-bpm):999.0;};
    std::stable_sort(out.begin(),out.end(),[&](const Hit& a,const Hit& b){
        if(!anyYear&&std::abs(a.year-year)!=std::abs(b.year-year)) return std::abs(a.year-year)<std::abs(b.year-year);
        if(tonal!=TonalFilter::any&&(a.key==tonic)!=(b.key==tonic)) return a.key==tonic;
        if(a.rank!=b.rank) return a.rank<b.rank;
        return diff(a)<diff(b);
    });
    if(out.size()>50) out.resize(50);
    return out;
}
template<class Predicate>
inline std::vector<Hit> recommendFiltered(const std::vector<Hit>& hits,int year,const std::string& tonic,
                                  double bpm,bool harmonics,const std::string& artist,
                                  const std::string& title,int yearTolerance,Predicate allowed)
{
    return recommendFiltered(hits,year,tonic,bpm,harmonics?TonalFilter::harmonic:TonalFilter::exact,
                             artist,title,yearTolerance,allowed);
}
template<class Predicate>
inline std::vector<Hit> recommendByRelease(const std::vector<Hit>& hits,int year,const std::string& tonic,
                                  double bpm,TonalFilter tonal,const std::string& artist,
                                  const std::string& title,int yearTolerance,Predicate allowed)
{
    return recommendFiltered(hits,year,tonic,bpm,tonal,artist,title,yearTolerance,[&](const Hit& h){
        return allowed(h)&&(yearTolerance<0||releaseConfidence(h)>0);
    });
}
template<class Predicate>
inline std::vector<Hit> recommendByRelease(const std::vector<Hit>& hits,int year,const std::string& tonic,
                                  double bpm,bool harmonics,const std::string& artist,
                                  const std::string& title,int yearTolerance,Predicate allowed)
{
    return recommendByRelease(hits,year,tonic,bpm,harmonics?TonalFilter::harmonic:TonalFilter::exact,
                              artist,title,yearTolerance,allowed);
}
inline std::vector<Hit> recommend(const std::vector<Hit>& hits, int year, const std::string& tonic,
                                  double bpm, bool harmonics, const std::string& artist,
                                  const std::string& title, int yearTolerance = 0)
{
    return recommendFiltered(hits,year,tonic,bpm,harmonics,artist,title,yearTolerance,[](const Hit&){return true;});
}
}
