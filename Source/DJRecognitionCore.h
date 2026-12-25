#pragma once
#include "DJLearningCore.h"
#include <array>
#include <complex>
#include <cstdint>
#include <functional>
#include <limits>

namespace rbsmart::recognition {
constexpr int rate=8000, fftSize=1024, hop=256, querySeconds=15, clipSeconds=30;
constexpr int postingLimit=100;
struct Mark {uint32_t hash;int frame;};
struct Posting {int track,frame;};
using Cancel=std::function<bool()>;

// Streaming downmix/resample input. No audio is saved or transmitted.
// Integrate samples across each output interval for inexpensive anti-aliasing.
class MonoResampler {
    double width=1,remain=1,acc=0;
public:
    explicit MonoResampler(double inputRate):width(inputRate/rate),remain(width){}
    template<class Output> void push(float value,Output output) {
        if(!std::isfinite(value))value=0;
        double take=1;
        while(take>1e-10){const double part=std::min(take,remain);
            acc+=part*value;remain-=part;take-=part;
            if(remain<=1e-10){output(float(acc/width));acc=0;remain=width;}
        }
    }
};

// Small FFT, with a fixed window and roots. Feature hashes encode quantized
// spectral peak triplets and relative time, not audio, waveforms or melodies.
struct FFTTables {
    std::array<float,fftSize> window{};
    std::array<int,fftSize> reversed{};
    std::array<std::complex<float>,fftSize/2> roots{};
    FFTTables(){
        constexpr double pi=3.14159265358979323846;
        for(int i=0;i<fftSize;++i){
            window[i]=float(0.5-0.5*std::cos(2*pi*i/(fftSize-1)));
            int x=i,y=0;for(int b=0;b<10;++b){y=(y<<1)|(x&1);x>>=1;}reversed[i]=y;
        }
        for(int i=0;i<fftSize/2;++i){const auto a=-2*pi*i/fftSize;roots[i]={float(std::cos(a)),float(std::sin(a))};}
    }
};
inline std::array<int,3> spectralPeaks(const float* samples,const FFTTables& t)
{
    std::array<std::complex<float>,fftSize> a{};
    double rms=0;
    for(int i=0;i<fftSize;++i){a[t.reversed[i]]={samples[i]*t.window[i],0};rms+=double(samples[i])*samples[i];}
    if(rms/fftSize<1e-7)return {};
    for(int len=2;len<=fftSize;len*=2)for(int j=0;j<fftSize;j+=len)for(int k=0;k<len/2;++k){
        const auto x=a[j+k],y=a[j+k+len/2]*t.roots[k*fftSize/len];a[j+k]=x+y;a[j+k+len/2]=x-y;
    }
    std::array<float,fftSize/2> power{};
    for(int i=0;i<fftSize/2;++i)power[i]=std::norm(a[i]);
    // Three separated frequency regions help avoid fingerprints determined
    // only by a common bass/drum loop. Use strong local spectral maxima.
    std::array<int,3> peaks{};
    const int bounds[]={24,90,200,445};
    for(int b=0;b<3;++b){
        float best=0;int chosen=0;
        for(int i=bounds[b];i<bounds[b+1];++i)
            if(power[i]>power[i-1]&&power[i]>=power[i+1]&&power[i]>best){best=power[i];chosen=i;}
        if(best>0.0001f&&best>rms*0.0001)peaks[b]=(chosen+1)/2;
    }
    return peaks;
}
inline std::vector<Mark> fingerprint(const std::vector<float>& samples,int anchorStep=4,int frameOffset=0,const Cancel& cancel={})
{
    static const FFTTables table;
    if(samples.size()<fftSize||samples.size()>size_t(rate)*120||anchorStep<1)return {};
    const int count=1+int((samples.size()-fftSize)/hop);
    std::vector<std::array<int,3>> peaks;peaks.reserve(size_t(count));
    for(int f=0;f<count;++f){if((f%64)==0&&cancel&&cancel())return {};peaks.push_back(spectralPeaks(samples.data()+size_t(f)*hop,table));}
    std::vector<Mark> out;out.reserve(size_t(count)*6/anchorStep);
    constexpr int delays[]={7,15};
    for(int f=0;f+delays[1]<count;f+=anchorStep){
        // Mix frequency regions so a single shared loop is insufficient.
        for(int band=0;band<3;++band){
            const int p=peaks[size_t(f)][band];if(!p)continue;
            for(int d=0;d<2;++d){
                const int dest=(band+d+1)%3,q=peaks[size_t(f+delays[d])][dest];
                const int z=peaks[size_t(f)][(band+1)%3];
                if(!q||!z)continue;
                // Three quantized peaks give much more discrimination than
                // two-peak hashes in a library of tens of thousands of files.
                const uint32_t h=uint32_t(p)|(uint32_t(q)<<8)|(uint32_t(z)<<16)|(uint32_t(band)<<24)|(uint32_t(d)<<26);
                out.push_back({h,f+frameOffset});
            }
        }
    }
    return out;
}
inline std::vector<float> respeed(const std::vector<float>& x,double factor)
{
    if(x.size()<2||factor<0.9||factor>1.1)return {};
    std::vector<float> y; y.reserve(size_t(double(x.size())/factor));
    for(double p=0;p+1<double(x.size());p+=factor){
        size_t i=size_t(p);const float mix=float(p-i);y.push_back(x[i]*(1-mix)+x[i+1]*mix);
    }
    return y;
}
struct Candidate {
    int track=0,votes=0,runner=0,distinct=0,span=0,offset=0;
    bool plausible()const{return track>0&&votes>=24&&distinct>=16&&span>=int(5.0*rate/hop);}
    bool accepted()const{return plausible()&&votes>=runner+8&&double(votes)>=1.55*runner;}
};
inline int bitCount(uint64_t x){int n=0;while(x){x&=x-1;++n;}return n;}
inline int offsetBin(int delta){return delta>=0?delta/8:-int((unsigned(-delta)+7)/8);}
struct Vote{
    int count=0,last=-1,firstFrame=0,lastFrame=0;uint64_t diversity=0;
};
inline uint64_t hashBit(uint32_t h)
{h^=h>>16;h*=0x7feb352du;h^=h>>15;return uint64_t(1)<<(h&63);}
// Lookup returns capped postings from the local fingerprint index.
template<class Lookup>
Candidate match(const std::vector<Mark>& marks,Lookup lookup,const Cancel& cancel={})
{
    std::unordered_map<uint64_t,Vote> votes;
    constexpr size_t cap=200000;
    for(size_t i=0;i<marks.size();++i)
    {
        if((i%32)==0&&cancel&&cancel())return {};
        const auto& mark=marks[i];auto posts=lookup(mark.hash);
        if(posts.size()>postingLimit)continue; // common hashes are nondiscriminative
        for(const auto& p:posts){
            if(p.track<=0)continue;
            // Stagger bins to tolerate a few frames of phase offset.
            for(int shift=0;shift<2;++shift){
                const int offset=offsetBin(p.frame-mark.frame+shift*4);
                const uint32_t bin=uint32_t(offset)*2u+uint32_t(shift);
                auto k=(uint64_t(uint32_t(p.track))<<32)|bin;
                auto it=votes.find(k);
                if(it==votes.end()){if(votes.size()>=cap)continue;it=votes.emplace(k,Vote{}).first;}
                auto& v=it->second;if(v.last==int(i))continue;
                if(v.count==0)v.firstFrame=mark.frame;
                v.lastFrame=mark.frame;v.last=int(i);++v.count;v.diversity|=hashBit(mark.hash);
            }
        }
    }
    std::unordered_map<int,Candidate> bestByTrack;
    for(auto& item:votes){
        const auto& v=item.second;const int track=int(item.first>>32);
        auto& c=bestByTrack[track];
        // Score based on aligned, diverse evidence spread over a time interval.
        const int distinct=bitCount(v.diversity),span=v.lastFrame-v.firstFrame;
        if(v.count>c.votes||(v.count==c.votes&&distinct>c.distinct))
            c={track,v.count,0,distinct,span,int(int32_t(uint32_t(item.first)))/2*8};
    }
    Candidate top;
    for(const auto& p:bestByTrack){
        auto c=p.second;
        if(c.votes>top.votes||(c.votes==top.votes&&c.track<top.track)){
            c.runner=std::max(top.votes,top.runner);top=c;
        }else top.runner=std::max(top.runner,c.votes);
    }
    return top;
}
struct Segment {
    double from=0,to=0;Hit track;int votes=0,runner=0;bool candidate=false;
};
struct Report {
    std::string source;std::vector<Segment> segments;int indexed=0;bool complete=false;
};
inline void append(Report& report,Segment s)
{
    if(s.to<=s.from)return;
    if(!report.segments.empty()){
        auto& last=report.segments.back();
        if(std::abs(last.to-s.from)<0.1&&last.candidate==s.candidate&&
           (!s.candidate||last.track.path==s.track.path)){
            last.to=s.to;last.votes=std::min(last.votes,s.votes);last.runner=std::max(last.runner,s.runner);return;
        }
    }
    report.segments.push_back(std::move(s));
}
inline std::string cleanField(std::string x,size_t limit=300)
{
    for(char& c:x)if(c=='\r'||c=='\n'||c=='\t')c=' ';
    x=trim(x);if(x.size()>limit){x.resize(limit);while(!x.empty()&&(static_cast<unsigned char>(x.back())&0xc0)==0x80)x.pop_back();
        while(!x.empty()&&static_cast<unsigned char>(x.back())>=0xc0)x.pop_back();}
    return x;
}
inline bool validIdentity(const Hit& t)
{
    const auto a=genreFold(t.artist);
    return !a.empty()&&a!="artistasinetiqueta"&&!genreFold(t.title).empty();
}
inline std::string confirmedTracklist(const Report& r,const std::vector<int>& selected)
{
    std::unordered_set<int> keep(selected.begin(),selected.end());
    std::ostringstream out;out<<djTrackHeader();
    for(size_t i=0;i<r.segments.size();++i){
        const auto& s=r.segments[i];if(!s.candidate||!keep.count(int(i))||!validIdentity(s.track))continue;
        // Preserve the original ordinal: unknown or unconfirmed rows create a
        // gap, so DJLearning cannot learn a transition across them.
        out<<cleanField(r.source)<<'\t'<<i+1<<'\t'<<cleanField(s.track.artist)<<'\t'<<cleanField(s.track.title)<<"\t\t"<<cleanField(s.track.genre)<<'\t';
        if(hasBpm(s.track.bpm))out<<s.track.bpm;
        out<<'\t'<<key(s.track.key)<<"\t\n";
    }
    return out.str();
}
inline std::string reportCsv(const Report& r)
{
    std::ostringstream out;out<<"Fuente,Inicio_s,Fin_s,Estado,Artista,Titulo,Genero,BPM,Key,Votos,Rival,Archivo\n";
    for(const auto& s:r.segments){
        out<<djCsv(r.source)<<','<<std::fixed<<std::setprecision(1)<<s.from<<','<<s.to<<','<<
        djCsv(s.candidate?"Candidato - revisar":"Sin identificar (o ambiguo)")<<','<<djCsv(s.track.artist)<<','<<djCsv(s.track.title)<<','<<djCsv(s.track.genre)<<',';
        if(hasBpm(s.track.bpm))out<<s.track.bpm;
        out<<','<<djCsv(s.track.key)<<','<<s.votes<<','<<s.runner<<','<<djCsv(s.track.path)<<'\n';
    }
    return out.str();
}
inline std::string packText(const std::string& s)
{
    static const char* digits="0123456789abcdef";std::string out;out.reserve(s.size()*2);
    for(unsigned char c:s){out+=digits[c>>4];out+=digits[c&15];}return out;
}
inline bool unpackText(const std::string& text,std::string& out)
{
    if(text.size()%2||text.size()>16384)return false;
    auto n=[](char c){return c>='0'&&c<='9'?c-'0':(c>='a'&&c<='f'?c-'a'+10:-1);};
    out.clear();for(size_t i=0;i<text.size();i+=2){const int a=n(text[i]),b=n(text[i+1]);if(a<0||b<0)return false;out+=char(a*16+b);}
    return true;
}
inline std::string serializeReport(const Report& r)
{
    std::ostringstream out;out<<"RB-RECOGNITION-1 "<<packText(r.source)<<' '<<r.indexed<<' '<<r.complete<<'\n'<<std::setprecision(10);
    for(const auto& s:r.segments)out<<s.from<<' '<<s.to<<' '<<s.votes<<' '<<s.runner<<' '<<s.candidate<<' '<<s.track.bpm<<' '
        <<std::quoted(packText(s.track.path))<<' '<<std::quoted(packText(s.track.artist))<<' '<<std::quoted(packText(s.track.title))<<' '
        <<std::quoted(packText(s.track.genre))<<' '<<std::quoted(packText(s.track.key))<<'\n';
    return out.str();
}
inline Report restoreReport(const std::string& data)
{
    Report r;std::istringstream in(data);std::string magic,source;
    if(!(in>>magic>>source>>r.indexed>>r.complete)||magic!="RB-RECOGNITION-1"||!unpackText(source,r.source)||r.source.empty()||r.indexed<0)return {};
    std::string line;std::getline(in,line);
    while(std::getline(in,line)){
        if(r.segments.size()>=1500)return {};
        std::istringstream row(line);Segment s;std::string path,artist,title,genre,k;
        if(!(row>>s.from>>s.to>>s.votes>>s.runner>>s.candidate>>s.track.bpm>>std::quoted(path)>>std::quoted(artist)>>std::quoted(title)>>std::quoted(genre)>>std::quoted(k))||
            !std::isfinite(s.from)||!std::isfinite(s.to)||s.from<0||s.to<=s.from||s.to>21601||
            (!r.segments.empty()&&s.from+0.01<r.segments.back().to)||
            !unpackText(path,s.track.path)||!unpackText(artist,s.track.artist)||!unpackText(title,s.track.title)||
            !unpackText(genre,s.track.genre)||!unpackText(k,s.track.key)||!std::isfinite(s.track.bpm))return {};
        if(s.candidate&&(s.track.path.empty()||!validIdentity(s.track)))return {};
        r.segments.push_back(std::move(s));
    }
    return r;
}
} // namespace
