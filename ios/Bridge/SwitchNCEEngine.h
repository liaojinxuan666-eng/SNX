#import <Foundation/Foundation.h>
#import <QuartzCore/CAMetalLayer.h>

NS_ASSUME_NONNULL_BEGIN

@interface SwitchNCEStatus : NSObject
@property (nonatomic, assign, readonly) BOOL jitEnabled;
@property (nonatomic, copy, readonly) NSString *vulkanIcdName;
@property (nonatomic, copy, readonly) NSString *vulkanIcdPath;
@property (nonatomic, assign, readonly) uint64_t residentMemoryMB;
@end

@interface SwitchNCEEngine : NSObject

+ (SwitchNCEStatus *)probeRuntimeEnvironment;

- (BOOL)bootGameAtPath:(NSString *)filePath
            metalLayer:(CAMetalLayer *)layer
                 width:(uint32_t)width
                height:(uint32_t)height
                 error:(NSError * _Nullable * _Nullable)error;

- (BOOL)startVulkanSmokeTestWithMetalLayer:(CAMetalLayer *)layer
                                     width:(uint32_t)width
                                    height:(uint32_t)height
                                     error:(NSError * _Nullable * _Nullable)error;

- (void)updateHidButtons:(uint64_t)buttonsMask;
- (void)stepFrame;
- (void)shutdown;

@property (nonatomic, assign, readonly) BOOL isRunning;
@property (nonatomic, copy, readonly) NSString *gpuBackendSummary;

@end

NS_ASSUME_NONNULL_END
