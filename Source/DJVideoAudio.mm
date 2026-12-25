#include "DJVideoAudio.h"
#include "DJRecognitionCore.h"
#include <memory>
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <AudioToolbox/AudioToolbox.h>

namespace rbsmart::recognition {
bool readLocalVideo(const std::string& path,const std::function<bool(std::vector<float>&&)>& onWindow,
                    const std::function<bool()>& cancelled,std::string& error)
{
    @autoreleasepool {
        NSString* name=[NSString stringWithUTF8String:path.c_str()];
        if(!name){error="Ruta no valida";return false;}
        NSURL* url=[NSURL fileURLWithPath:name];
        AVURLAsset* asset=[AVURLAsset URLAssetWithURL:url options:nil];
        NSArray<AVAssetTrack*>* tracks=[asset tracksWithMediaType:AVMediaTypeAudio];
        if(tracks.count!=1){error=tracks.count==0?"El archivo no tiene audio compatible":"El archivo tiene varias pistas de audio; exporta una pista local";return false;}
        const double duration=CMTimeGetSeconds(asset.duration);
        if(!std::isfinite(duration)||duration<=0||duration>6*3600){error="Duracion no valida o superior a seis horas";return false;}
        NSError* nativeError=nil;
        AVAssetReader* reader=[[AVAssetReader alloc] initWithAsset:asset error:&nativeError];
        if(!reader){error="No se pudo abrir el video";return false;}
        NSDictionary* settings=@{AVFormatIDKey:@(kAudioFormatLinearPCM),AVLinearPCMBitDepthKey:@32,
            AVLinearPCMIsFloatKey:@YES,AVLinearPCMIsBigEndianKey:@NO,AVLinearPCMIsNonInterleaved:@NO};
        AVAssetReaderTrackOutput* output=[[AVAssetReaderTrackOutput alloc] initWithTrack:tracks[0] outputSettings:settings];
        auto releaseObjects=[&]{
#if !__has_feature(objc_arc)
            [output release];[reader release];
#endif
        };
        if(!output||![reader canAddOutput:output]){error="Audio del video no compatible";releaseObjects();return false;}
        [reader addOutput:output];output.alwaysCopiesSampleData=NO;
        if(![reader startReading]){error="No se pudo decodificar audio";releaseObjects();return false;}
        std::vector<float> window;window.reserve(size_t(rate)*querySeconds);
        std::unique_ptr<MonoResampler> resampler;
        double inputRate=0;bool stopped=false,failed=false;
        while(!stopped&&!failed&&!(cancelled&&cancelled())){
            @autoreleasepool {
                CMSampleBufferRef sample=[output copyNextSampleBuffer];
                if(!sample)break;
                auto description=CMSampleBufferGetFormatDescription(sample);
                const auto* format=description?CMAudioFormatDescriptionGetStreamBasicDescription(description):nullptr;
                auto block=CMSampleBufferGetDataBuffer(sample);
                if(!format||!block||format->mFormatID!=kAudioFormatLinearPCM||
                    !(format->mFormatFlags&kAudioFormatFlagIsFloat)||
                    (format->mFormatFlags&kAudioFormatFlagIsNonInterleaved)||format->mBitsPerChannel!=32||
                    format->mChannelsPerFrame<1||format->mChannelsPerFrame>8||
                    format->mSampleRate<8000||format->mSampleRate>192000||
                    (inputRate>0&&inputRate!=format->mSampleRate)){
                    failed=true;error="Formato PCM no compatible";CFRelease(sample);break;
                }
                if(!resampler){inputRate=format->mSampleRate;resampler=std::make_unique<MonoResampler>(inputRate);}
                const auto bytes=CMBlockBufferGetDataLength(block);
                if(bytes>16*1024*1024||bytes%(sizeof(float)*format->mChannelsPerFrame)!=0){
                    failed=true;error="Bloque de audio no valido";CFRelease(sample);break;
                }
                std::vector<float> pcm(bytes/sizeof(float));
                if(CMBlockBufferCopyDataBytes(block,0,bytes,pcm.data())!=noErr){
                    failed=true;error="No se pudo leer el bloque de audio";CFRelease(sample);break;
                }
                const unsigned channels=format->mChannelsPerFrame;CFRelease(sample);
                for(size_t i=0;i<pcm.size()&&!stopped;i+=channels){
                    float sum=0;for(unsigned ch=0;ch<channels;++ch)sum+=pcm[i+ch];
                    resampler->push(sum/float(channels),[&](float x){
                        if(stopped)return;window.push_back(x);
                        if(window.size()==size_t(rate)*querySeconds){
                            stopped=!onWindow(std::move(window));window.clear();window.reserve(size_t(rate)*querySeconds);
                        }
                    });
                }
            }
        }
        if(stopped||(cancelled&&cancelled())){[reader cancelReading];error="Cancelado";releaseObjects();return false;}
        if(failed||reader.status!=AVAssetReaderStatusCompleted){if(error.empty())error="Error durante lectura del video";releaseObjects();return false;}
        if(!window.empty()&&!onWindow(std::move(window))){error="Cancelado";releaseObjects();return false;}
        releaseObjects();return true;
    }
}
}
