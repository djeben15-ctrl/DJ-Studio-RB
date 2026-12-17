#include "SmartMixCore.h"
#include <cassert>
#include <iostream>
#include <fstream>
#include <sstream>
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