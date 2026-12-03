// 此檢視只顯示合成影像，不接收目的視窗的輸入。
@interface X64ArmDwmThumbnailView : NSView
@property(nonatomic) BOOL capturePending;
@property(nonatomic) NSSize captureSize;
@property(nonatomic, weak) NSWindow* sourceWindow;
@property(nonatomic, strong) NSTimer* timer;
@property(nonatomic) CGWindowID captureWindow;
@property(nonatomic) NSRect normalizedCrop;
@property(nonatomic, strong) id captureFilter;
- (void)applyImage:(CGImageRef)image;
- (void)captureWindowNumber:(CGWindowID)number size:(NSSize)size;
@end
@implementation X64ArmDwmThumbnailView
- (void)dealloc { [_timer invalidate]; }
- (NSView*)hitTest:(NSPoint)point { (void)point; return nil; }
- (void)applyImage:(CGImageRef)image {
    if (!image || !self.superview) return;
    const auto crop = self.normalizedCrop;
    const auto width = static_cast<CGFloat>(CGImageGetWidth(image)), height = static_cast<CGFloat>(CGImageGetHeight(image));
    CGImageRef visible = CGImageCreateWithImageInRect(image, CGRectMake(crop.origin.x * width, crop.origin.y * height,
        crop.size.width * width, crop.size.height * height));
    if (!visible) return;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    self.layer.contents = (__bridge id)visible;
    [CATransaction commit];
    CGImageRelease(visible);
}
- (void)viewDidMoveToSuperview {
    [super viewDidMoveToSuperview];
    if (!self.superview) { [self.timer invalidate]; self.timer = nil; self.captureWindow = 0; }
}
- (void)captureWindowNumber:(CGWindowID)number size:(NSSize)size {
    if (@available(macOS 14.4, *)) {
        self.captureSize = size;
        if (!self.timer) {
            __weak X64ArmDwmThumbnailView* weakView = self;
            self.timer = [NSTimer timerWithTimeInterval:1.0 / 60.0 repeats:YES block:^(NSTimer*) {
                auto* view = weakView;
                if (!view.superview || !view.sourceWindow.visible || view.sourceWindow.sharingType == NSWindowSharingNone) return;
                [view captureWindowNumber:view.captureWindow size:view.captureSize];
            }];
            [NSRunLoop.mainRunLoop addTimer:self.timer forMode:NSRunLoopCommonModes];
        }
        if (self.captureWindow != number) { self.captureWindow = number; self.captureFilter = nil; }
        if (self.capturePending || !number) return;
        self.capturePending = YES;
        __weak X64ArmDwmThumbnailView* weakView = self;
        if (!self.captureFilter) {
            [SCShareableContent getCurrentProcessShareableContentWithCompletionHandler:^(SCShareableContent* content, NSError*) {
                SCContentFilter* filter = nil;
                for (SCWindow* window in content.windows) if (window.windowID == number) {
                    filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:window];
                    break;
                }
                dispatch_async(dispatch_get_main_queue(), ^{
                    auto* view = weakView;
                    if (view.captureWindow == number) view.captureFilter = filter;
                    view.capturePending = NO;
                });
            }];
            return;
        }
        auto* config = [SCStreamConfiguration new];
        const auto scale = std::min({1.0, 16384.0 / std::max(1.0, size.width), 16384.0 / std::max(1.0, size.height),
                                     std::sqrt(16777216.0 / std::max(1.0, size.width * size.height))});
        config.width = static_cast<size_t>(std::max(1.0, size.width * scale));
        config.height = static_cast<size_t>(std::max(1.0, size.height * scale));
        config.colorSpaceName = kCGColorSpaceSRGB;
        config.showsCursor = NO;
        config.ignoreShadowsSingleWindow = YES;
        [SCScreenshotManager captureImageWithFilter:self.captureFilter configuration:config
            completionHandler:^(CGImageRef image, NSError* error) {
                if (image) CGImageRetain(image);
                dispatch_async(dispatch_get_main_queue(), ^{
                    auto* view = weakView;
                    if (!error && view.captureWindow == number && view.superview) [view applyImage:image];
                    else if (error) view.captureFilter = nil;
                    view.capturePending = NO;
                    if (image) CGImageRelease(image);
                });
            }];
    }
}
@end
