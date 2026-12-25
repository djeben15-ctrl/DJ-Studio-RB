#include "DJRecognitionCore.h"
#include <cassert>
#include <iostream>
#include <random>
using namespace rbsmart;
using namespace rbsmart::recognition;
// Original synthetic signal with time-varying spectral components; no real music.
static std::vector<float> synthetic(int seed,int duration){
    std::mt19937 g(seed);std::vector<float> x(size_t(duration)*rate);double p1=0,p2=0,p3=0;
    for(size_t i=0;i<x.size();++i){
        static constexpr double tau=6.283185307179586;
        if(i%960==0){p1=260+(g()%380);p2=750+(g()%650);p3=1650+(g()%1350);}
        const auto t=double(i)/rate;
        x[i]=float(0.25*std::sin(tau*p1*t)+0.2*std::sin(tau*p2*t)+0.16*std::sin(tau*p3*t));
    }return x;
}
int main(){
    const auto a=synthetic(42,32),b=synthetic(912,32),c=synthetic(152,32);
    std::unordered_map<uint32_t,std::vector<Posting>> index;
    for(const auto& m:fingerprint(a))index[m.hash].push_back({1,m.frame});
    for(const auto& m:fingerprint(b))index[m.hash].push_back({2,m.frame});
    auto lookup=[&](uint32_t h){auto it=index.find(h);return it==index.end()?std::vector<Posting>{}:it->second;};
    const auto from=size_t(3.317*rate);std::vector<float> q(a.begin()+from,a.begin()+from+15*rate);
    for(auto& v:q)v*=0.5f;
    const auto good=match(fingerprint(q,2),lookup);
    std::cout<<"positive: "<<good.track<<" "<<good.votes<<" / "<<good.runner<<" distinct "<<good.distinct<<" span "<<good.span<<"\n";
    assert(good.track==1&&good.accepted());
    const auto bad=match(fingerprint(c,2),lookup);assert(!bad.accepted());
    for(const auto& m:fingerprint(a))index[m.hash].push_back({3,m.frame});
    const auto ambiguous=match(fingerprint(q,2),lookup);assert(!ambiguous.accepted());
    Report r;r.source="Set de prueba";r.complete=true;
    Hit h;h.path="/a";h.artist="Artista A";h.title="Tema A";h.genre="Salsa";h.bpm=100;h.key="8A";
    append(r,{0,15,h,50,1,true});append(r,{15,30,h,60,1,true});
    append(r,{30,45,{},0,0,false});
    Hit z=h;z.path="/b";z.artist="Artista B";
    append(r,{45,60,z,50,1,true});
    assert(r.segments.size()==3&&r.segments[0].to==30);
    DJLearning l;auto x=l.import(confirmedTracklist(r,{0,1,2}));assert(x.added==2&&l.trackEdges.empty());
    assert(l.rows.count({"Set de prueba",3})==1);
    assert(reportCsv(r).find("Sin identificar")!=std::string::npos);
    auto restored=restoreReport(serializeReport(r));
    assert(restored.source==r.source&&restored.complete&&restored.segments.size()==3&&restored.segments[2].track.artist=="Artista B");
    assert(restoreReport("bad").segments.empty());
    std::cout<<"DJ recognition: different signal, gain/offset, ambiguous match and unconfirmed gaps passed\n";
}
