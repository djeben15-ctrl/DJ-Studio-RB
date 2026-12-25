#include "DJLearningCore.h"
#include <cassert>
#include <iostream>
using namespace rbsmart;
static Hit song(const char* artist,const char* title,const char* genre,double bpm,const char* k,const char* path)
{Hit h;h.artist=artist;h.title=title;h.genre=genre;h.bpm=bpm;h.key=k;h.path=path;return h;}
int main(){
    DJLearning learning;
    const std::string rows=std::string(djTrackHeader())+
        "DJ A\t1\tAlpha\tUno\t\tCumbia\t100\t8A\t2\n"
        "DJ A\t2\tBeta\tDos\t\tSalsa\t106\t8A\t3\n"
        "DJ A\t3\tGamma\tTres\tClub edit\tHouse\t112\t9A\t4\n"
        "DJ B\t1\tGamma\tTres\tClub edit\tHouse\t112\t9A\t4\n"
        "DJ B\t3\tDelta\tCuatro\t\tRock\t118\t9A\t5\n"
        "DJ B\t4\tError\tTrack\t\tRock\tNaN\t9A\t5\n";
    auto imp=learning.import(rows);assert(imp.added==5&&imp.rejected==1);
    assert(learning.genreVotes({"cumbia"},{"salsa"})==1);
    assert(learning.genreVotes({"house"},{"rock"})==0);
    auto again=learning.import(rows);assert(again.added==0&&again.duplicates==5);
    DJLearning restored;assert(restored.import(learning.serialize()).added==5);
    assert(restored.trackVotes("alpha|uno","beta|dos")==1);
    assert(restored.energy("gamma|tresclubedit")==4);
    const auto seed=song("Alpha","Uno","Cumbia",100,"8A","/music/01");
    std::vector<Hit> songs{
        seed,song("Beta","Dos","Salsa",106,"8A","/music/02"),
        song("Gamma","Tres Club edit","House",112,"9A","/music/03"),
        song("Theta","Bad key","House",103,"2B","/music/04"),
        song("Iota","Fast","House",130,"8A","/music/05"),
        song("Loc","Far","Cumbia",104,"8A","/other/06"),
        song("Epsilon","Otro","Cumbia",101,"","/music/07"),
        song("Zeta","Final","House",118,"9A","/music/08"),
        song("Eta","Otra","Cumbia",99,"8A","/music/09")
    };
    LiveGenreIndex idx;idx.rebuild(songs);NextTrackModel memory;
    auto allowed=[](const Hit& h){return h.path.find("/music/")==0;};
    DJOptions opts;opts.target="House";opts.length=3;opts.energy=1;
    auto plan=djPlan(songs,idx,seed,memory,learning,opts,allowed);
    assert(plan.reached&&plan.steps.size()==3&&plan.steps[0].choice.index==1&&plan.steps[1].choice.index==2);
    assert(plan.steps[0].blue&&!plan.steps[1].blue);
    auto prev=seed;
    for(auto& r:plan.steps){const auto& next=songs[r.choice.index];assert(djBlue(prev,next)&&allowed(next));prev=next;}
    assert(plan.steps[0].referenceDJ);
    opts.target.clear();opts.length=1;opts.related=false;
    auto rank=djPlan(songs,idx,seed,memory,learning,opts,allowed);
    assert(rank.steps.size()==2&&rank.steps[0].blue&&!rank.steps[1].blue);
    assert(rank.steps[1].choice.fit==NextFit::partial);
    const auto want=djWishlist(learning,{seed,song("Gamma","Tres","House",112,"9A","/music/10")},true);
    assert(want.size()==4&&want[0].sources.size()==2&&want[0].state=="Version por verificar");
    const auto changed=djWishlist(learning,{seed,songs[2]},true);
    assert(std::any_of(changed.begin(),changed.end(),[](const auto& w){return w.track.artist=="Gamma"&&w.state=="En biblioteca";}));
    const auto incomplete=djWishlist(learning,{},false);
    assert(incomplete[0].state=="Pendiente de escaneo");
    assert(djCsv("=cmd")=="\"'=cmd\"");
    assert(djExportWishlist(want,true).find("Prioridad")!=std::string::npos);
    assert(djProfileCount==4&&!djProfileAt(0)&&!djProfileAt(5));
    assert(djProfileAt(3)->median==113.8&&djProfileAt(4)->median==116.8);
    assert(djProfileArtistIds(djProfileAt(3)).count("grupo5")&&
           !djProfileArtistIds(djProfileAt(4)).count("grupo5"));
    const auto cpSeed=song("Ref","Inicio","Cumbia",114,"8A","/music/ref");
    const std::vector<Hit> cpTracks{
        song("Otros","Compatible","Cumbia",114,"8A","/music/a"),
        song("Grupo 5","Compatible","Cumbia",114,"8A","/music/b"),
        song("Grupo 5","No compatible","Cumbia",114,"2B","/music/c"),
        song("Grupo 5","Muy rapido","Cumbia",140,"8A","/music/d")
    };
    LiveGenreIndex cpIndex;cpIndex.rebuild(cpTracks);
    DJOptions cpOpts;cpOpts.profile=djProfileAt(3);
    auto cpRank=djRank(cpTracks,cpIndex,cpSeed,memory,learning,cpOpts,allowed,10);
    assert(cpRank.size()==2&&cpRank.front().choice.index==1&&cpRank.front().blue);
    cpOpts.profile=djProfileAt(4);
    cpRank=djRank(cpTracks,cpIndex,cpSeed,memory,learning,cpOpts,allowed,10);
    assert(cpRank.size()==2&&cpRank.front().choice.index==0);
    std::cout<<"DJ Learning, wishlist, bridges, blue reference and safety checks OK\n";
}
