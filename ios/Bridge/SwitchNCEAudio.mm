#import "SwitchNCEAudio.h"

#import <AudioToolbox/AudioToolbox.h>
#include <atomic>
#include <cstring>

namespace {

constexpr size_t kRingCapacitySamples = 48000 * 2 / 4; // 250ms stereo ring (<200KB RAM)

struct AudioRing {
    int16_t samples[kRingCapacitySamples]{};
    std::atomic<size_t> read_pos{0};
    std::atomic<size_t> write_pos{0};

    void Push(const int16_t* src, size_t count) {
        size_t w = write_pos.load(std::memory_order_relaxed);
        const size_t r = read_pos.load(std::memory_order_acquire);
        for (size_t i = 0; i < count; ++i) {
            const size_t next = (w + 1) % kRingCapacitySamples;
            if (next == r) break; // Drop newest on overrun to avoid blocking guest
            samples[w] = src[i];
            w = next;
        }
        write_pos.store(w, std::memory_order_release);
    }

    void Pop(int16_t* dst, size_t count) {
        size_t r = read_pos.load(std::memory_order_relaxed);
        const size_t w = write_pos.load(std::memory_order_acquire);
        size_t i = 0;
        while (i < count && r != w) {
            dst[i++] = samples[r];
            r = (r + 1) % kRingCapacitySamples;
        }
        read_pos.store(r, std::memory_order_release);
        if (i < count) {
            std::memset(dst + i, 0, (count - i) * sizeof(int16_t));
        }
    }
};

OSStatus AudioRenderCallback(void* inRefCon,
                             AudioUnitRenderActionFlags* /*ioActionFlags*/,
                             const AudioTimeStamp* /*inTimeStamp*/,
                             UInt32 /*inBusNumber*/,
                             UInt32 inNumberFrames,
                             AudioBufferList* ioData) {
    auto* ring = static_cast<AudioRing*>(inRefCon);
    if (!ioData || ioData->mNumberBuffers == 0) return noErr;
    auto* dst = static_cast<int16_t*>(ioData->mBuffers[0].mData);
    ring->Pop(dst, static_cast<size_t>(inNumberFrames) * 2u);
    return noErr;
}

} // namespace

@implementation SwitchNCEAudioOutput {
    AudioComponentInstance _audioUnit;
    AudioRing _ring;
    BOOL _running;
}

- (void)dealloc {
    [self stop];
}

- (BOOL)isRunning {
    return _running;
}

- (BOOL)start {
    if (_running) return YES;

    AudioComponentDescription desc{};
    desc.componentType = kAudioUnitType_Output;
    desc.componentSubType = kAudioUnitSubType_RemoteIO;
    desc.componentManufacturer = kAudioUnitManufacturer_Apple;

    AudioComponent comp = AudioComponentFindNext(nullptr, &desc);
    if (!comp || AudioComponentInstanceNew(comp, &_audioUnit) != noErr) {
        return NO;
    }

    AudioStreamBasicDescription fmt{};
    fmt.mSampleRate = 48000.0;
    fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    fmt.mFramesPerPacket = 1;
    fmt.mChannelsPerFrame = 2;
    fmt.mBitsPerChannel = 16;
    fmt.mBytesPerPacket = 4;
    fmt.mBytesPerFrame = 4;
    AudioUnitSetProperty(_audioUnit, kAudioUnitProperty_StreamFormat,
                         kAudioUnitScope_Input, 0, &fmt, sizeof(fmt));

    AURenderCallbackStruct cb{};
    cb.inputProc = AudioRenderCallback;
    cb.inputProcRefCon = &_ring;
    AudioUnitSetProperty(_audioUnit, kAudioUnitProperty_SetRenderCallback,
                         kAudioUnitScope_Input, 0, &cb, sizeof(cb));

    if (AudioUnitInitialize(_audioUnit) != noErr || AudioOutputUnitStart(_audioUnit) != noErr) {
        AudioComponentInstanceDispose(_audioUnit);
        _audioUnit = nullptr;
        return NO;
    }

    _running = YES;
    return YES;
}

- (void)stop {
    if (_audioUnit) {
        AudioOutputUnitStop(_audioUnit);
        AudioUnitUninitialize(_audioUnit);
        AudioComponentInstanceDispose(_audioUnit);
        _audioUnit = nullptr;
    }
    _running = NO;
}

- (void)enqueuePcmSamples:(const int16_t *)interleavedStereo frameCount:(size_t)frames {
    if (!interleavedStereo || frames == 0) return;
    _ring.Push(interleavedStereo, frames * 2u);
}

@end
