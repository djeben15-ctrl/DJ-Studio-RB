#pragma once
#include "DJRecognitionStore.h"
#include "DJVideoAudio.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <chrono>
#include <memory>

namespace rbsmart::recognition {
using Progress=std::function<void(const juce::String&)>;
inline juce::String js(const std::string& s){return juce::String::fromUTF8(s.c_str());}
inline std::string fileRevision(const juce::File& f)
{return std::to_string(f.getSize())+":"+std::to_string(f.getLastModificationTime().toMilliseconds());}

inline std::vector<Mark> fingerprintFile(const juce::File& f,const Cancel& cancelled)
{
    juce::AudioFormatManager fm;fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(f));
    if(!reader||reader->sampleRate<8000||reader->sampleRate>192000||reader->lengthInSamples<=0||double(reader->lengthInSamples)/reader->sampleRate>24*3600)return {};
    const auto n=std::min<juce::int64>(reader->lengthInSamples,juce::int64(reader->sampleRate*clipSeconds));
    if(n<juce::int64(reader->sampleRate*8))return {};
    const auto end=reader->lengthInSamples-n;
    std::vector<juce::int64> starts{0};if(end>=n/2)starts.push_back(end/2);if(end>=n)starts.push_back(end);
    std::vector<Mark> marks;
    for(auto start:starts){
        if(cancelled&&cancelled())return {};
        // Align excerpt origins to the fingerprint hop clock as far as the
        // source's sample rate permits.
        const int frameOffset=int(std::llround(double(start)/reader->sampleRate*rate/hop));
        start=std::min(end,juce::int64(std::llround(double(frameOffset)*hop/rate*reader->sampleRate)));
        MonoResampler down(reader->sampleRate);std::vector<float> pcm;pcm.reserve(size_t(rate)*clipSeconds);
        juce::AudioBuffer<float> buffer(2,4096);
        bool ok=true;
        for(juce::int64 at=0;at<n;){
            if(cancelled&&cancelled())return {};
            const int count=int(std::min<juce::int64>(4096,n-at));buffer.clear();
            if(!reader->read(&buffer,0,count,start+at,true,true)){ok=false;break;}
            const auto* l=buffer.getReadPointer(0);const auto* r=buffer.getReadPointer(1);
            for(int i=0;i<count;++i)down.push(reader->numChannels==1?l[i]:(l[i]+r[i])*0.5f,[&](float v){pcm.push_back(v);});
            at+=count;
        }
        if(!ok)continue;
        auto part=fingerprint(pcm,4,frameOffset,cancelled);
        marks.insert(marks.end(),part.begin(),part.end());
    }
    std::sort(marks.begin(),marks.end(),[](const Mark& a,const Mark& b){return a.frame==b.frame?a.hash<b.hash:a.frame<b.frame;});
    marks.erase(std::unique(marks.begin(),marks.end(),[](const Mark& a,const Mark& b){return a.frame==b.frame&&a.hash==b.hash;}),marks.end());
    return marks;
}
struct IndexResult{int added=0,saved=0,skipped=0;bool complete=false;std::string error;};
inline IndexResult indexLibrary(const std::vector<Hit>& tracks,const juce::File& database,const Cancel& cancelled,const Progress& progress)
{
    IndexResult result;Store store(database.getFullPathName().toStdString());
    if(!store.ok()){result.error=store.error();return result;}
    auto last=std::chrono::steady_clock::now()-std::chrono::seconds(2);int done=0;
    for(const auto& h:tracks){
        if(cancelled&&cancelled()){result.error="Pausado: el avance ya guardado se conserva";return result;}
        if(++done%25==1){const auto free=database.getParentDirectory().getBytesFreeOnVolume();
            if(free>=0&&free<juce::int64(2)*1024*1024*1024){result.error="Menos de 2 GB libres: indice detenido";return result;}}
        const juce::File f(js(h.path));
        if(!f.existsAsFile()){++result.skipped;continue;}
        const auto rev=fileRevision(f);
        if(store.idFor(h.path,rev)>0){++result.saved;}
        else{
            auto marks=fingerprintFile(f,cancelled);
            if(cancelled&&cancelled()){result.error="Pausado: el avance ya guardado se conserva";return result;}
            if(marks.size()<40||fileRevision(f)!=rev){++result.skipped;}
            else if(!store.put(h.path,rev,marks)){result.error=store.error();return result;}
            else ++result.added;
        }
        const auto now=std::chrono::steady_clock::now();
        if(progress&&now-last>std::chrono::milliseconds(750)){
            progress("Huellas: "+juce::String(done)+"/"+juce::String(int(tracks.size()))+" | Nuevas "+juce::String(result.added)+" | Guardadas "+juce::String(result.saved));last=now;
        }
    }
    result.complete=true;return result;
}
inline Report recognizeVideo(const std::vector<Hit>& tracks,const juce::File& video,const juce::File& database,const Cancel& cancelled,const Progress& progress,std::string& error)
{
    Report r;const auto stamp=fileRevision(video);
    r.source=cleanField(video.getFileNameWithoutExtension().toStdString(),190)+" ["+stamp+"]";
    Store store(database.getFullPathName().toStdString());if(!store.ok()){error=store.error();return r;}
    std::unordered_map<int,Hit> verified;std::unordered_set<int> ids;
    if(progress)progress("Comprobando huellas en la biblioteca seleccionada...");
    for(const auto& h:tracks){
        if(cancelled&&cancelled()){error="Cancelado";return r;}
        juce::File f(js(h.path));if(!f.existsAsFile())continue;
        const int id=store.idFor(h.path,fileRevision(f));if(id>0){verified.emplace(id,h);ids.insert(id);}
    }
    r.indexed=int(ids.size());if(ids.empty()){error="No hay huellas de la biblioteca actual. Indexa una carpeta primero.";return r;}
    double at=0;
    auto query=[&](std::vector<float>&& pcm){
        if(cancelled&&cancelled())return false;
        Segment s;s.from=at;s.to=at+double(pcm.size())/rate;at=s.to;
        auto lookup=[&](uint32_t h){return store.lookup(h,ids);};
        Candidate best;
        if(pcm.size()>=size_t(rate)*7){
            best=match(fingerprint(pcm,2,0,cancelled),lookup,cancelled);
            // Optional speed alternatives, only when the original is inconclusive.
            if(!best.accepted())for(double factor:{0.97,1.03}){
                if(cancelled&&cancelled())return false;
                auto alternative=match(fingerprint(respeed(pcm,factor),2,0,cancelled),lookup,cancelled);
                if(alternative.votes>best.votes){
                    if(best.track!=alternative.track)alternative.runner=std::max(alternative.runner,best.votes);
                    best=alternative;
                }else if(alternative.track!=best.track)best.runner=std::max(best.runner,alternative.votes);
            }
        }
        if(cancelled&&cancelled())return false;
        s.votes=best.votes;s.runner=best.runner;
        if(best.accepted()){
            auto it=verified.find(best.track);
            if(it!=verified.end()&&validIdentity(it->second)){s.track=it->second;s.candidate=true;}
        }
        append(r,std::move(s));
        if(progress)progress("Reconociendo video: "+juce::String(int(at/60))+":"+juce::String(int(at)%60).paddedLeft('0',2)+" | "+juce::String(int(r.segments.size()))+" tramos");
        return true;
    };
    r.complete=readLocalVideo(video.getFullPathName().toStdString(),query,cancelled,error);
    if(fileRevision(video)!=stamp){r.segments.clear();r.complete=false;error="El archivo de video cambio durante el analisis";}
    return r;
}
}
