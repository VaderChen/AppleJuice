// Windows.Media.SpeechSynthesis 的宿主後端：NSSpeechSynthesizer 合成到暫存 AIFF（不出聲），讀回後轉成 PCM16。
// AVSpeechSynthesizer 的緩衝區回呼只經主執行緒佇列送出；引擎主執行緒只在客體抽 GUI 訊息時才跑 run loop，
// Windows 的合成器在 MTA 也不需要抽訊息，所以改用可在任何執行緒完成的檔案輸出。語音清單與合成共用同一份語音目錄。
// SSML 以 XML 解析後轉成語音引擎的內嵌指令（[[slnc]]、[[rate]]、[[pbas]]、[[volm]]）；客體文字中的 [[ 一律拆開，不會被當成指令。
#include "x64arm/speech_synthesis.hpp"
#import <AVFAudio/AVFAudio.h>
#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace x64arm::speech {
namespace {
constexpr std::uint32_t e_invalidarg = 0x80070057U, e_fail = 0x80004005U, e_timeout = 0x800705B4U;

std::u16string utf16(NSString* text) {
    if (!text) return {};
    std::u16string value(static_cast<std::size_t>(text.length), u'\0');
    if (!value.empty()) [text getCharacters:reinterpret_cast<unichar*>(value.data()) range:NSMakeRange(0, text.length)];
    return value;
}
NSString* ns(const std::u16string& text) {
    return [[NSString alloc] initWithCharacters:reinterpret_cast<const unichar*>(text.data()) length:text.size()];
}
bool blank(const std::u16string& text) {
    return std::all_of(text.begin(), text.end(), [](char16_t c) { return c == u' ' || c == u'\t' || c == u'\r' || c == u'\n'; });
}
// 自訂指令分隔符不會生效（設定後仍辨識 [[ ]]），所以拆開客體文字中的 [[，讓它照文字唸出。
NSString* plain(NSString* text) {
    NSMutableString* value = [text mutableCopy];
    while ([value rangeOfString:@"[["].location != NSNotFound)
        [value replaceOccurrencesOfString:@"[[" withString:@"[ [" options:0 range:NSMakeRange(0, value.length)];
    return value;
}

// SSML → 內嵌指令。prosody 以堆疊保存絕對值，離開元素時恢復外層設定。
struct Prosody {
    double rate, pitch, volume;
};
struct SsmlWriter {
    NSMutableString* out = [NSMutableString string];
    double base_rate{}, base_pitch{};
    std::vector<Prosody> stack;
    void command(NSString* text) { [out appendFormat:@" [[%@]] ", text]; }
    void silence(double ms) {
        if (ms > 0) command([NSString stringWithFormat:@"slnc %d", static_cast<int>(std::lround(std::min(ms, 10000.0)))]);
    }
    void apply(const Prosody& value) {
        command([NSString stringWithFormat:@"rate %.1f", std::clamp(base_rate * value.rate, 40.0, 1000.0)]);
        command([NSString stringWithFormat:@"pbas %.2f", std::clamp(base_pitch + 12.0 * std::log2(value.pitch), 1.0, 127.0)]);
        command([NSString stringWithFormat:@"volm %.3f", std::clamp(value.volume, 0.0, 1.0)]);
    }
};
double number_prefix(NSString* text, NSString** rest) {
    NSScanner* scanner = [NSScanner scannerWithString:text];
    double value = 0;
    if (![scanner scanDouble:&value]) return NAN;
    *rest = [[text substringFromIndex:scanner.scanLocation] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    return value;
}
// break time="300ms"／"1.5s"，或 strength。
double break_ms(NSXMLElement* element) {
    if (NSString* time = [element attributeForName:@"time"].stringValue) {
        NSString* unit = nil;
        const double value = number_prefix(time, &unit);
        if (std::isnan(value) || value < 0) return -1;
        if (!unit.length || [unit isEqualToString:@"ms"]) return value;
        if ([unit isEqualToString:@"s"]) return value * 1000.0;
        return -1;
    }
    NSString* strength = [element attributeForName:@"strength"].stringValue ?: @"medium";
    NSDictionary* table = @{@"none" : @0, @"x-weak" : @100, @"weak" : @200, @"medium" : @400, @"strong" : @700, @"x-strong" : @1200};
    NSNumber* value = table[strength];
    return value ? value.doubleValue : -1;
}
// prosody 屬性：具名等級、倍數、百分比或相對值（音高另接受半音 st）。
double relative(NSString* text, double current, NSDictionary* named, bool pitch, bool volume) {
    if (!text.length) return current;
    if (NSNumber* value = named[text]) return value.doubleValue;
    NSString* unit = nil;
    const double value = number_prefix(text, &unit);
    if (std::isnan(value)) return NAN;
    const bool signed_value = [text hasPrefix:@"+"] || [text hasPrefix:@"-"];
    if ([unit isEqualToString:@"%"]) return signed_value ? current * (1.0 + value / 100.0) : value / 100.0;
    if (pitch && [unit isEqualToString:@"st"]) return current * std::exp2(value / 12.0);
    if (pitch && [unit isEqualToString:@"Hz"]) return signed_value ? current * (1.0 + value / 200.0) : value / 200.0;
    if (volume && [unit isEqualToString:@"dB"]) return current * std::pow(10.0, value / 20.0);
    if (unit.length) return NAN;
    if (volume) return signed_value ? current + value / 100.0 : value / 100.0;
    return signed_value ? current + value : value;
}
bool convert(NSXMLNode* node, SsmlWriter& writer) {
    if (node.kind == NSXMLTextKind) {
        [writer.out appendString:plain(node.stringValue ?: @"")];
        return true;
    }
    if (node.kind != NSXMLElementKind) return true;
    auto* element = static_cast<NSXMLElement*>(node);
    NSString* name = element.localName ?: element.name;
    if ([name isEqualToString:@"break"]) {
        const auto ms = break_ms(element);
        if (ms < 0) return false;
        writer.silence(ms);
        return true;
    }
    if ([name isEqualToString:@"mark"] || [name isEqualToString:@"lexicon"] || [name isEqualToString:@"meta"] ||
        [name isEqualToString:@"metadata"])
        return true;
    if ([name isEqualToString:@"sub"]) {
        NSString* alias = [element attributeForName:@"alias"].stringValue;
        if (!alias) return false;
        [writer.out appendString:plain(alias)];
        return true;
    }
    bool pushed = false;
    if ([name isEqualToString:@"prosody"]) {
        auto next = writer.stack.back();
        next.rate = relative([element attributeForName:@"rate"].stringValue, next.rate,
                             @{@"x-slow" : @0.5, @"slow" : @0.75, @"medium" : @1.0, @"fast" : @1.5, @"x-fast" : @2.0, @"default" : @1.0},
                             false, false);
        next.pitch = relative([element attributeForName:@"pitch"].stringValue, next.pitch,
                              @{@"x-low" : @0.7, @"low" : @0.85, @"medium" : @1.0, @"high" : @1.15, @"x-high" : @1.3, @"default" : @1.0},
                              true, false);
        next.volume = relative([element attributeForName:@"volume"].stringValue, next.volume,
                               @{@"silent" : @0.0, @"x-soft" : @0.2, @"soft" : @0.4, @"medium" : @0.6, @"loud" : @0.8, @"x-loud" : @1.0,
                                 @"default" : @1.0},
                               false, true);
        if (std::isnan(next.rate) || std::isnan(next.pitch) || std::isnan(next.volume) || next.rate <= 0 || next.pitch <= 0) return false;
        writer.stack.push_back(next);
        writer.apply(next);
        pushed = true;
    }
    for (NSXMLNode* child in element.children)
        if (!convert(child, writer)) return false;
    if (pushed) {
        writer.stack.pop_back();
        writer.apply(writer.stack.back());
    }
    if ([name isEqualToString:@"p"]) writer.silence(300);
    else if ([name isEqualToString:@"s"]) writer.silence(150);
    else [writer.out appendString:@" "];
    return true;
}
NSString* ssml_commands(NSString* text, double rate, double pitch, double volume, std::uint32_t& error) {
    NSError* failure = nil;
    NSXMLDocument* document = [[NSXMLDocument alloc] initWithXMLString:text options:NSXMLNodeOptionsNone error:&failure];
    NSXMLElement* root = document.rootElement;
    if (!document || !root || ![(root.localName ?: root.name) isEqualToString:@"speak"]) {
        error = e_invalidarg;
        return nil;
    }
    SsmlWriter writer;
    writer.base_rate = rate;
    writer.base_pitch = pitch;
    writer.stack.push_back({1.0, 1.0, volume});
    if (!convert(root, writer)) {
        error = e_invalidarg;
        return nil;
    }
    return writer.out;
}

void append(Audio& audio, AVAudioPCMBuffer* buffer) {
    const auto frames = static_cast<std::size_t>(buffer.frameLength);
    const auto channels = static_cast<std::size_t>(std::max<AVAudioChannelCount>(buffer.format.channelCount, 1));
    const bool interleaved = buffer.format.isInterleaved;
    const auto stride = static_cast<std::size_t>(std::max<NSUInteger>(buffer.stride, 1));
    auto& out = audio.samples;
    out.reserve(out.size() + frames * channels);
    const auto sample = [&](std::size_t frame, std::size_t channel) -> std::int16_t {
        const auto index = interleaved ? frame * stride + channel : frame * stride;
        switch (buffer.format.commonFormat) {
        case AVAudioPCMFormatFloat32: {
            const float* data = interleaved ? buffer.floatChannelData[0] : buffer.floatChannelData[channel];
            return static_cast<std::int16_t>(std::lround(std::clamp(data[index], -1.0f, 1.0f) * 32767.0f));
        }
        case AVAudioPCMFormatInt16: {
            const std::int16_t* data = interleaved ? buffer.int16ChannelData[0] : buffer.int16ChannelData[channel];
            return data[index];
        }
        case AVAudioPCMFormatInt32: {
            const std::int32_t* data = interleaved ? buffer.int32ChannelData[0] : buffer.int32ChannelData[channel];
            return static_cast<std::int16_t>(data[index] >> 16);
        }
        default:
            return 0;
        }
    };
    for (std::size_t frame = 0; frame < frames; ++frame)
        for (std::size_t channel = 0; channel < channels; ++channel) out.push_back(sample(frame, channel));
}
std::uint32_t read_file(NSURL* url, Audio& audio) {
    NSError* error = nil;
    AVAudioFile* file = [[AVAudioFile alloc] initForReading:url error:&error];
    if (!file) return e_fail;
    AVAudioFormat* format = file.processingFormat;
    audio.sample_rate = static_cast<unsigned>(std::lround(format.sampleRate));
    audio.channels = std::max<unsigned>(format.channelCount, 1);
    constexpr AVAudioFrameCount chunk = 16384;
    AVAudioPCMBuffer* buffer = [[AVAudioPCMBuffer alloc] initWithPCMFormat:format frameCapacity:chunk];
    if (!buffer) return e_fail;
    while (file.framePosition < file.length) {
        if (![file readIntoBuffer:buffer frameCount:chunk error:&error]) return e_fail;
        if (!buffer.frameLength) break;
        append(audio, buffer);
    }
    return 0;
}
// 語音目錄排除 AVFoundation 標為趣味聲音的項目；只列合成器實際可用的語音。
bool novelty(NSString* identifier) {
    if (@available(macOS 14.0, *)) {
        AVSpeechSynthesisVoice* voice = [AVSpeechSynthesisVoice voiceWithIdentifier:identifier];
        return voice && (voice.voiceTraits & AVSpeechSynthesisVoiceTraitIsNoveltyVoice);
    }
    return false;
}
}  // namespace

std::vector<Voice> voices() {
    std::vector<Voice> result;
    @autoreleasepool {
        NSLocale* english = [NSLocale localeWithLocaleIdentifier:@"en_US"];
        for (NSString* identifier in NSSpeechSynthesizer.availableVoices) {
            if (novelty(identifier)) continue;
            NSDictionary* attributes = [NSSpeechSynthesizer attributesForVoice:identifier];
            NSString* name = attributes[@"VoiceNameRoot"] ?: attributes[NSVoiceName];
            NSString* language = attributes[@"VoiceLanguage"]
                                     ?: [attributes[NSVoiceLocaleIdentifier] stringByReplacingOccurrencesOfString:@"_" withString:@"-"];
            if (!name.length || !language.length) continue;
            Voice item;
            item.id = utf16(identifier);
            item.name = utf16(name);
            item.language = utf16(language);
            NSString* language_name = [english localizedStringForLocaleIdentifier:language] ?: language;
            item.description = utf16([NSString stringWithFormat:@"%@ - %@", name, language_name]);
            item.gender = [attributes[NSVoiceGender] isEqualToString:NSVoiceGenderMale] ? 0 : 1;
            AVSpeechSynthesisVoice* preferred = [AVSpeechSynthesisVoice voiceWithLanguage:language];
            item.preferred = preferred && [preferred.identifier isEqualToString:identifier];
            result.push_back(std::move(item));
        }
    }
    return result;
}

std::uint32_t synthesize(const Request& request, Audio& audio) {
    audio = {};
    // 空白文字只產生 WAVE 標頭；合成器對空字串不寫檔。
    if (!request.ssml && blank(request.text)) return 0;
    @autoreleasepool {
        NSSpeechSynthesizer* synthesizer = request.voice.empty() ? nil : [[NSSpeechSynthesizer alloc] initWithVoice:ns(request.voice)];
        if (!synthesizer) synthesizer = [[NSSpeechSynthesizer alloc] init];
        if (!synthesizer) return e_fail;
        NSError* error = nil;
        const double base_rate = synthesizer.rate > 0 ? synthesizer.rate : 175.0;
        NSNumber* pitch_value = [synthesizer objectForProperty:NSSpeechPitchBaseProperty error:&error];
        const double base_pitch = pitch_value ? pitch_value.doubleValue : 44.0;
        const double rate = std::isfinite(request.rate) && request.rate > 0 ? request.rate : 1.0;
        const double pitch = std::clamp(std::isfinite(request.pitch) ? request.pitch : 1.0, 0.5, 2.0);
        const double volume = std::clamp(std::isfinite(request.volume) ? request.volume : 1.0, 0.0, 1.0);
        synthesizer.rate = static_cast<float>(std::clamp(base_rate * rate, 40.0, 1000.0));
        [synthesizer setObject:@(base_pitch + 12.0 * std::log2(pitch)) forProperty:NSSpeechPitchBaseProperty error:&error];
        synthesizer.volume = static_cast<float>(volume);
        NSString* text = nil;
        if (request.ssml) {
            std::uint32_t failure = 0;
            text = ssml_commands(ns(request.text), synthesizer.rate, base_pitch + 12.0 * std::log2(pitch), volume, failure);
            if (!text) return failure;
        } else {
            text = plain(ns(request.text));
        }
        if (!text.length || [[text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] length] == 0) return 0;
        NSString* name = [NSString stringWithFormat:@"applejuice-speech-%@.aiff", NSUUID.UUID.UUIDString];
        NSURL* url = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:name]];
        if (![synthesizer startSpeakingString:text toURL:url]) return e_fail;
        // 上限依文字長度放寬；逾時停止合成並視為失敗。
        const auto seconds = std::min<double>(120.0, 15.0 + static_cast<double>(request.text.size()) * 0.15);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
        std::uint32_t result = 0;
        while (synthesizer.isSpeaking) {
            if (std::chrono::steady_clock::now() >= deadline) {
                [synthesizer stopSpeaking];
                result = e_timeout;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (!result) result = read_file(url, audio);
        [NSFileManager.defaultManager removeItemAtURL:url error:nil];
        if (result) audio = {};
        return result;
    }
}
}  // namespace x64arm::speech

#pragma clang diagnostic pop
