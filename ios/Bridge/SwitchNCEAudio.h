#pragma once

#import <Foundation/Foundation.h>
#include <stdint.h>
#include <stddef.h>

NS_ASSUME_NONNULL_BEGIN

// Lock-free 48 kHz Stereo S16LE AudioUnit output for Horizon OS audren:u.
@interface SwitchNCEAudioOutput : NSObject

- (BOOL)start;
- (void)stop;
- (void)enqueuePcmSamples:(const int16_t *)interleavedStereo frameCount:(size_t)frames;

@property (nonatomic, assign, readonly) BOOL isRunning;

@end

NS_ASSUME_NONNULL_END
