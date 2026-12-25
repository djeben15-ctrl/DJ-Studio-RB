#pragma once
#include <functional>
#include <string>
#include <vector>
namespace rbsmart::recognition {
// Native decoder streams normalized 8kHz mono windows, no temp audio files.
bool readLocalVideo(const std::string& path,const std::function<bool(std::vector<float>&&)>& onWindow,
                    const std::function<bool()>& cancelled,std::string& error);
}
