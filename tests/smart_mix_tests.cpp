#include "SmartMixCore.h"
#include <cassert>
#include <iostream>
#include <fstream>
#include <sstream>
#include <chrono>
int main(int argc,char** argv){
 using namespace rbsmart;
 assert(key("C")=="8B" && key("Am")=="8A" && key("Db")=="3B");
 assert(key("12a")=="12A" && key("C;D").empty() && compatible("12A","1A"));
 auto c=parseCatalog("artist,title,year,key,bpm,rank,genre,path,year_kind\nA,\"Title, one\",2000,8A,120,2,Pop,/local/a.mp3,release\nB,Other,2000,7A,130,1,Rock,,chart\nC,Old,1999,8A,120,1,Rock,,release\nD,Wrong,2000,9B,128,3,Pop,,release\n");
 assert(c.size()==4&&c[0].title=="Title, one");
 assert(recommend(c,2000,"8A",120,false,"","").size()==1);
 assert(recommend(c,2000,"8A",120,true,"","").size()==2);
 auto near=recommend(c,2000,"8A",120,true,"","",2);
 assert(near.size()==3 && near.front().year==2000 && near.back().year==1999);
 assert(recommend(c,2000,"8A",120,false,"A","Title, one").empty());
 assert(parseCatalog(serialize(c))[0].path=="/local/a.mp3");
 assert(parseCatalog(serialize(c),true)[0].path.empty());
 auto d=parseCatalog("song,artist,date,weeks_at_number_one,simplified_key,bpm,cdr_genre\nA,B,1980-01-01,5,Am,110,Pop\n",true);
 assert(d.size()==1 && d[0].key=="8A" && d[0].rank==1 && d[0].yearKind=="chart");
 assert(csv("a,\"unterminated").empty());
 auto library=parseCatalog("artist,title,year,key,bpm,rank,genre,path,year_kind,revision\nLocal,Song,0,8A,122,999999,,/music/song.mp3,library,123:45\n");
 assert(library.size()==1 && library[0].yearKind=="library" && library[0].revision=="123:45");
 assert(recommend(library,2000,"8A",120,true,"","",0).empty());
 assert(recommend(library,0,"8A",120,true,"","",-1).size()==1);
 assert(parseCatalog(serialize(library))[0].revision=="123:45");
 auto spotify=parseRanking("rank,uri,artist_names,track_name,streams\n1,spotify:track:1,Act,Track A,555\n2,spotify:track:2,\"Artist, Two\",Track B,444\n","Spotify","PE","regional-pe-weekly-2026-11-20.csv");
 assert(spotify.size()==2&&spotify[0].source=="Spotify"&&spotify[0].rank==1&&spotify[0].year==2026&&spotify[0].yearKind=="chart"&&spotify[0].key.empty());
 auto shazam=parseRanking("Rank,Title,Artist\n3,Song,Artist One\n","Shazam","Global","chart.csv");
 assert(shazam.size()==1&&shazam[0].year==0&&shazam[0].period.empty()&&shazam[0].key.empty());
 assert(parseCatalog(serialize(shazam)).size()==1&&parseCatalog(serialize(shazam))[0].source=="Shazam");
 auto oldSpotify=parseRanking("Position,Track Name,Artist,Streams,URL\n42,Test Song,Artist One,100,https://example.org\n","Spotify","Global","chart.csv");
 assert(oldSpotify.size()==1&&oldSpotify[0].rank==42&&oldSpotify[0].year==0);
 Hit metadata;metadata.artist="Artist One";metadata.title="Song";metadata.key="8A";metadata.bpm=120;metadata.year=2023;metadata.yearKind="library";metadata.path="/music/song.mp3";
 enrichRanking(shazam[0],metadata);assert(shazam[0].key=="8A"&&shazam[0].year==2023&&shazam[0].yearKind=="library"&&shazam[0].rank==3);
 assert(recommend(shazam,2023,"8A",120,false,"","").size()==1);
 assert(recommend(spotify,2026,"8A",120,true,"","").empty());
 assert(chartPeriod("regional-pe-2025-01-01.csv")=="2025-01-01");
 // The filtered search must preserve the established first-match and rank order.
 auto filtered=recommendFiltered(c,2000,"8A",120,true,"","",0,[](const Hit& h){return h.yearKind=="release";});
 assert(filtered.size()==1&&filtered[0].artist=="A");
 std::vector<Hit> large;large.reserve(50000);
 for(int i=0;i<50000;++i){Hit h;h.artist="Artist"+std::to_string(i%10000);h.title="Song";h.year=2020;h.key="8A";h.rank=i+1;large.push_back(h);}
 auto begin=std::chrono::steady_clock::now();
 auto fast=recommend(large,0,"8A",0,false,"Artist0","Song",-1);
 auto millis=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-begin).count();
 assert(fast.size()==50&&fast.front().artist=="Artist1"&&fast.back().rank==51);
 std::cout<<"50k catalog provisional key search: "<<millis<<" ms\n";
 if(argc>1){
     std::ifstream f(argv[1]);std::ostringstream stream;stream<<f.rdbuf();
     auto bundled=parseCatalog(stream.str(),true);
     assert(bundled.size()>1100);
     size_t valid=0;for(auto& h:bundled){if(!h.key.empty())++valid;assert(h.yearKind=="chart"&&h.path.empty());}
     assert(valid>1000);
     assert(!recommend(bundled,2022,"8A",120,true,"","",2).empty());
     std::cout<<"Bundled chart: "<<bundled.size()<<" records, "<<valid<<" usable keys\n";
 }
 std::cout<<"Smart Mix core: all tests passed\n";
}