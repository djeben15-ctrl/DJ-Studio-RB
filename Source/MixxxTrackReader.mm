#include "MixxxTrackReader.h"
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>

namespace rbmixxx
{
namespace
{
std::string utf8(CFStringRef str)
{
    if (!str) return {};
    const auto size = CFStringGetMaximumSizeForEncoding(CFStringGetLength(str), kCFStringEncodingUTF8);
    if (size <= 0 || size > 32768) return {};
    juce::HeapBlock<char> data(static_cast<size_t>(size) + 1);
    return CFStringGetCString(str, data.getData(), size + 1, kCFStringEncodingUTF8)
        ? std::string(data.getData()) : std::string{};
}

std::string cgTitle(pid_t pid)
{
    // Window metadata only, no screenshots. Filter to Mixxx's process ID.
    CFArrayRef windows = CGWindowListCopyWindowInfo(kCGWindowListOptionAll, kCGNullWindowID);
    if (!windows) return {};
    std::string found;
    bool ambiguous = false;
    for (CFIndex i = 0; i < CFArrayGetCount(windows); ++i)
    {
        auto d = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(windows, i));
        auto owner = static_cast<CFNumberRef>(CFDictionaryGetValue(d, kCGWindowOwnerPID));
        auto layer = static_cast<CFNumberRef>(CFDictionaryGetValue(d, kCGWindowLayer));
        int ownerPid = -1, layerId = -1;
        if (!owner || !layer || !CFNumberGetValue(owner, kCFNumberIntType, &ownerPid)
            || !CFNumberGetValue(layer, kCFNumberIntType, &layerId) || ownerPid != pid || layerId != 0) continue;
        const auto raw = static_cast<CFStringRef>(CFDictionaryGetValue(d, kCGWindowName));
        if (!raw || CFGetTypeID(raw) != CFStringGetTypeID()) continue;
        auto title = titleInfo(utf8(raw));
        if (title.empty()) continue;
        if (!found.empty() && found != title) ambiguous = true;
        found = std::move(title);
    }
    CFRelease(windows);
    return ambiguous ? std::string{} : found;
}
std::string axTitle(pid_t pid)
{
    if (!AXIsProcessTrusted()) return {};
    auto app = AXUIElementCreateApplication(pid);
    if (!app) return {};
    AXUIElementSetMessagingTimeout(app, 0.12f);
    CFTypeRef rawWindows = nullptr;
    std::string found;
    bool ambiguous = false;
    if (AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &rawWindows) == kAXErrorSuccess
        && rawWindows && CFGetTypeID(rawWindows) == CFArrayGetTypeID())
    {
        const auto windows = static_cast<CFArrayRef>(rawWindows);
        for (CFIndex i = 0; i < CFArrayGetCount(windows) && i < 8; ++i)
        {
            auto window = static_cast<AXUIElementRef>(const_cast<void*>(CFArrayGetValueAtIndex(windows,i)));
            CFTypeRef raw = nullptr;
            if (AXUIElementCopyAttributeValue(window, kAXTitleAttribute, &raw) == kAXErrorSuccess
                && raw && CFGetTypeID(raw) == CFStringGetTypeID())
            {
                auto title = titleInfo(utf8(static_cast<CFStringRef>(raw)));
                if (!title.empty())
                {
                    if (!found.empty() && found != title) ambiguous = true;
                    found = std::move(title);
                }
            }
            if (raw) CFRelease(raw);
        }
    }
    if (rawWindows) CFRelease(rawWindows);
    CFRelease(app);
    return ambiguous ? std::string{} : found;
}
}
NowPlaying readNowPlaying(const std::string& cachedInfo, const Identity& cachedIdentity)
{
    @autoreleasepool
    {
        NowPlaying result;
        auto apps = [NSRunningApplication runningApplicationsWithBundleIdentifier:@"org.mixxx.mixxx"];
        // Multiple instances cannot safely be correlated to one MIDI stream.
        result.running = [apps count] == 1;
        if (!result.running) return result;
        const pid_t pid = [[apps objectAtIndex:0] processIdentifier];
        result.info = cgTitle(pid);
        if (result.info.empty()) result.info = axTitle(pid);
        if (result.info.empty()) return result;
        const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
        auto db = home.getChildFile("Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/mixxxdb.sqlite");
        if (!db.existsAsFile()) db = home.getChildFile("Library/Application Support/Mixxx/mixxxdb.sqlite");
        result.databaseFound = db.existsAsFile();
        if (!result.databaseFound) return result;
        // Reuse a previously resolved exact path while the same native title
        // remains active; unsuccessful resolutions are retried.
        if (result.info == cachedInfo && !cachedIdentity.path.empty())
            result.identity = cachedIdentity;
        else result.identity = findIdentity(db.getFullPathName().toStdString(), result.info);
        return result;
    }
}
}
