#include "LegacyDeckReader.h"
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>

namespace rblegacy
{
namespace
{
struct Value
{
    CFTypeRef value = nullptr;
    explicit Value(AXUIElementRef element, CFStringRef key)
    {
        if (AXUIElementCopyAttributeValue(element, key, &value) != kAXErrorSuccess)
        {
            if (value) CFRelease(value);
            value = nullptr;
        }
    }
    ~Value() { if (value) CFRelease(value); }
    Value(const Value&) = delete;
    Value& operator=(const Value&) = delete;
};
juce::String text(AXUIElementRef element, CFStringRef key)
{
    Value v(element, key);
    if (!v.value || CFGetTypeID(v.value) != CFStringGetTypeID()) return {};
    auto string = static_cast<CFStringRef>(v.value);
    const auto size = CFStringGetMaximumSizeForEncoding(CFStringGetLength(string), kCFStringEncodingUTF8);
    if (size < 0 || size > 32768) return {};
    juce::HeapBlock<char> data(static_cast<size_t>(size) + 1);
    if (!CFStringGetCString(string, data.getData(), size + 1, kCFStringEncodingUTF8)) return {};
    return juce::String::fromUTF8(data.getData());
}
bool point(AXUIElementRef element, CGPoint& p)
{
    Value v(element, kAXPositionAttribute);
    return v.value && CFGetTypeID(v.value) == AXValueGetTypeID()
        && AXValueGetValue(static_cast<AXValueRef>(const_cast<void*>(v.value)), static_cast<AXValueType>(kAXValueCGPointType), &p);
}
bool size(AXUIElementRef element, CGSize& s)
{
    Value v(element, kAXSizeAttribute);
    return v.value && CFGetTypeID(v.value) == AXValueGetTypeID()
        && AXValueGetValue(static_cast<AXValueRef>(const_cast<void*>(v.value)), static_cast<AXValueType>(kAXValueCGSizeType), &s);
}
bool musicName(const juce::String& s)
{
    return s.endsWithIgnoreCase(".mp3") || s.endsWithIgnoreCase(".wav")
        || s.endsWithIgnoreCase(".aif") || s.endsWithIgnoreCase(".aiff")
        || s.endsWithIgnoreCase(".ogg") || s.endsWithIgnoreCase(".flac")
        || s.endsWithIgnoreCase(".m4a");
}
struct Candidate
{
    Snapshot snapshot;
    std::array<bool,2> ambiguous{};
};
void inspect(AXUIElementRef e, double midpoint, Candidate& c, int depth, int& remaining)
{
    if (remaining-- <= 0 || depth > 16) return;
    const auto role = text(e, kAXRoleAttribute);
    const bool button = role == "AXButton" || role == "AXCheckBox";
    const bool label = role == "AXStaticText" || role == "AXTextField";
    if (button || label)
    {
        auto t = text(e, kAXTitleAttribute).trim();
        if (t.isEmpty() || (label && !musicName(t)))
        {
            const auto val = text(e, kAXValueAttribute).trim();
            if (val.isNotEmpty()) t = val;
        }
        const auto upper = t.toUpperCase();
        const bool playButton = button && (upper == "PLAY" || upper == "PLAYING" || upper == "PAUSE");
        const bool track = label && musicName(t);
        if (playButton || track)
        {
            CGPoint p{}; CGSize s{};
            if (point(e,p))
            {
                size(e,s);
                const int deck = p.x + s.width * 0.5 < midpoint ? 0 : 1;
                auto& d = c.snapshot.decks[deck];
                if (playButton)
                {
                    d.hasPlayButton = true;
                    d.playing = d.playing || upper == "PLAYING" || upper == "PAUSE";
                }
                else
                {
                    if (d.filename.isNotEmpty() && d.filename != t) c.ambiguous[deck] = true;
                    else d.filename = t;
                }
            }
        }
        return;
    }
    Value children(e, kAXChildrenAttribute);
    if (!children.value || CFGetTypeID(children.value) != CFArrayGetTypeID()) return;
    const auto array = static_cast<CFArrayRef>(children.value);
    for (CFIndex i=0; i<CFArrayGetCount(array) && remaining>0; ++i)
    {
        auto child = CFArrayGetValueAtIndex(array,i);
        if (child && CFGetTypeID(child)==AXUIElementGetTypeID())
            inspect(static_cast<AXUIElementRef>(const_cast<void*>(child)), midpoint, c, depth+1, remaining);
    }
}
}
bool permissionGranted() { return AXIsProcessTrusted(); }
void requestPermission()
{
    const void* keys[] = { kAXTrustedCheckOptionPrompt };
    const void* vals[] = { kCFBooleanTrue };
    auto options = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1,
                      &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (options) { AXIsProcessTrustedWithOptions(options); CFRelease(options); }
}
Snapshot readDJStudio()
{
    @autoreleasepool
    {
        Snapshot best;
        if (!permissionGranted()) return best;
        // Read only the known DJ Studio RB process. No screen capture, audio, keyboard or mouse injection.
        NSArray<NSRunningApplication*>* apps =
            [NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.djstudiorb.app"];
        for (NSRunningApplication* app in apps)
        {
            best.running = true;
            AXUIElementRef element = AXUIElementCreateApplication(app.processIdentifier);
            if (!element) continue;
            AXUIElementSetMessagingTimeout(element, 0.12f);
            {
                Value windows(element, kAXWindowsAttribute);
                if (windows.value && CFGetTypeID(windows.value) == CFArrayGetTypeID())
                {
                    const auto array = static_cast<CFArrayRef>(windows.value);
                    int windowBudget = 5;
                    for (CFIndex i=0; i<CFArrayGetCount(array) && windowBudget-- > 0; ++i)
                    {
                        auto w = CFArrayGetValueAtIndex(array,i);
                        if (!w || CFGetTypeID(w)!=AXUIElementGetTypeID()) continue;
                        auto win = static_cast<AXUIElementRef>(const_cast<void*>(w));
                        CGPoint p{}; CGSize s{};
                        if (!point(win,p) || !size(win,s) || s.width<300) continue;
                        int budget=230;
                        Candidate candidate;
                        candidate.snapshot.running = true;
                        inspect(win, p.x+s.width*0.5, candidate, 0, budget);
                        for (int d=0;d<2;++d)
                            if (candidate.ambiguous[d]) candidate.snapshot.decks[d].filename.clear();
                        auto& a=candidate.snapshot.decks[0]; auto& b=candidate.snapshot.decks[1];
                        // Require deck PLAY controls to exclude the music library and other windows.
                        if (a.hasPlayButton && b.hasPlayButton)
                        {
                            candidate.snapshot.readable = true;
                            best = candidate.snapshot;
                            break;
                        }
                    }
                }
            }
            CFRelease(element);
            if (best.readable) break;
        }
        return best;
    }
}
}
