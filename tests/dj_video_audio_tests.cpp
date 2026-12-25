#include "DJVideoAudio.h"
#include "DJRecognitionCore.h"
#include <cassert>
#include <iostream>
int main(int argc,char** argv){
    using namespace rbsmart::recognition;
    if(argc!=2)return 1;
    size_t count=0,windows=0;std::string error;
    bool ok=readLocalVideo(argv[1],[&](std::vector<float>&& pcm){
        ++windows;count+=pcm.size();
        assert(pcm.size()<=size_t(rate*querySeconds));
        return true;
    },[]{return false;},error);
    std::cout<<"Native decoder: "<<windows<<" windows, "<<count<<" samples "<<error<<"\n";
    // Source is a 19-second synthetic PCM file, possibly AAC-encoded.
    assert(ok&&windows==2&&count>=size_t(rate*18)&&count<=size_t(rate*20));
}
