// SPDX-License-Identifier: BSD-2-Clause-Patent
// Apple Control Center–style Bento popover implementation for ErhaiStatus.
#import "StatusPopoverView.h"
#include <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <string.h>

static NSString *LPop(NSString *key) {
    return NSLocalizedString(key, nil);
}

static const CGFloat kPopoverWidth = 360.0;
static const CGFloat kPadX         = 12.0;
static const CGFloat kInnerWidth   = 336.0;
static const CGFloat kTileWidth    = 164.0;
static const CGFloat kTileGap      = 8.0;
static const CGFloat kCardRadius   = 12.0;
// Between the memory row's used text and its pressure text: the pressure dot and a gap on each side.
static const CGFloat kMemRowGap    = 10.5;

static BOOL isDarkAppearance(NSAppearance *appearance) {
    NSAppearanceName match = [appearance bestMatchFromAppearancesWithNames:@[
        NSAppearanceNameAqua,
        NSAppearanceNameDarkAqua,
    ]];
    return [match isEqualToString:NSAppearanceNameDarkAqua];
}

static NSColor *bentoCardFillColor(BOOL hovered) {
    NSAppearance *app = [NSAppearance currentDrawingAppearance] ?: [NSApp effectiveAppearance];
    BOOL dark = isDarkAppearance(app);
    if (dark) {
        return [NSColor colorWithWhite:1.0 alpha:(hovered ? 0.095 : 0.065)];
    }
    return [NSColor colorWithWhite:1.0 alpha:(hovered ? 0.76 : 0.62)];
}

static NSColor *bentoHairlineColor(void) {
    return [[NSColor separatorColor] colorWithAlphaComponent:0.45];
}

static NSColor *subtleTrackColor(void) {
    NSAppearance *app = [NSAppearance currentDrawingAppearance] ?: [NSApp effectiveAppearance];
    return isDarkAppearance(app)
        ? [NSColor colorWithWhite:1.0 alpha:0.09]
        : [NSColor colorWithWhite:0.0 alpha:0.075];
}

static NSString *formatBytesCompact(uint64_t bytes) {
    static const double kKiB = 1024.0;
    static const double kMiB = 1024.0 * 1024.0;
    static const double kGiB = 1024.0 * 1024.0 * 1024.0;
    if (bytes == 0) return @"0 MB";
    if ((double)bytes >= kGiB) {
        double gb = (double)bytes / kGiB;
        return gb >= 100.0
            ? [NSString stringWithFormat:@"%.0f GB", gb]
            : [NSString stringWithFormat:@"%.1f GB", gb];
    }
    if ((double)bytes >= kMiB) {
        double mb = (double)bytes / kMiB;
        return mb >= 10.0
            ? [NSString stringWithFormat:@"%.0f MB", mb]
            : [NSString stringWithFormat:@"%.1f MB", mb];
    }
    if ((double)bytes >= kKiB) {
        return [NSString stringWithFormat:@"%.0f KB", (double)bytes / kKiB];
    }
    return [NSString stringWithFormat:@"%llu B", (unsigned long long)bytes];
}

// GiB without a unit: whole numbers and values from 100 up without a decimal, so 127.9 of 128 reads "128/128".
static NSString *formatGiBValue(uint64_t bytes) {
    double gb = (double)bytes / (1024.0 * 1024.0 * 1024.0);
    BOOL whole = gb >= 99.95 || fabs(gb - round(gb)) < 0.05;
    return [NSString stringWithFormat:whole ? @"%.0f" : @"%.1f", gb];
}

// The width a label needs to show text untruncated (the cell insets its text by 2 points on each side).
static CGFloat labelWidth(NSTextField *label, NSString *text) {
    return ceil([text sizeWithAttributes:@{ NSFontAttributeName: label.font }].width) + 4.0;
}

static NSString *formatTimeRemaining(unsigned minutes, BOOL toFull) {
    if (minutes == 0 || minutes >= 65535) return nil;
    unsigned h = minutes / 60;
    unsigned m = minutes % 60;
    if (h == 0) {
        return [NSString stringWithFormat:LPop(toFull ? @"power.timeToFullMin" : @"power.timeToEmptyMin"), m];
    }
    if (m == 0) {
        return [NSString stringWithFormat:LPop(toFull ? @"power.timeToFullHrExact" : @"power.timeToEmptyHrExact"), h];
    }
    return [NSString stringWithFormat:LPop(toFull ? @"power.timeToFullHr" : @"power.timeToEmptyHr"), h, m];
}

static NSString *localizedThermalLabel(NSProcessInfoThermalState state) {
    switch (state) {
        case NSProcessInfoThermalStateNominal:  return LPop(@"thermal.nominal");
        case NSProcessInfoThermalStateFair:     return LPop(@"thermal.fair");
        case NSProcessInfoThermalStateSerious:  return LPop(@"thermal.serious");
        case NSProcessInfoThermalStateCritical: return LPop(@"thermal.critical");
    }
    return LPop(@"thermal.nominal");
}

static NSColor *thermalDotColor(NSProcessInfoThermalState state) {
    switch (state) {
        case NSProcessInfoThermalStateNominal:  return [NSColor systemGreenColor];
        case NSProcessInfoThermalStateFair:     return [NSColor systemYellowColor];
        case NSProcessInfoThermalStateSerious:  return [NSColor systemOrangeColor];
        case NSProcessInfoThermalStateCritical: return [NSColor systemRedColor];
    }
    return [NSColor systemGreenColor];
}

static NSString *localizedPressureShort(int level) {
    if (level >= 4) return LPop(@"mem.pressure.critical");
    if (level >= 2) return LPop(@"mem.pressure.warn");
    return LPop(@"mem.pressure.normal");
}

static NSColor *pressureColorForLevel(int level) {
    if (level >= 4) return [NSColor systemRedColor];
    if (level >= 2) return [NSColor systemOrangeColor];
    return [NSColor systemGreenColor];
}

static NSString *truncateComposedString(NSString *str, NSUInteger maxUnits) {
    if (str.length <= maxUnits) return str;
    NSRange r = [str rangeOfComposedCharacterSequencesForRange:NSMakeRange(0, maxUnits)];
    if (r.location == 0 && r.length > 0 && r.length < str.length) {
        return [str substringWithRange:r];
    }
    return str;
}

static NSTextField *makeLabel(NSFont *font, NSColor *color, NSTextAlignment align) {
    NSTextField *lbl = [NSTextField labelWithString:@""];
    lbl.font = font;
    lbl.textColor = color;
    lbl.alignment = align;
    lbl.lineBreakMode = NSLineBreakByTruncatingTail;
    return lbl;
}

static NSString *formatPacketCount(uint64_t n) {
    static NSNumberFormatter *sFmt = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        sFmt = [[NSNumberFormatter alloc] init];
        sFmt.numberStyle = NSNumberFormatterDecimalStyle;
        sFmt.usesGroupingSeparator = YES;
    });
    return [sFmt stringFromNumber:@(n)] ?: [NSString stringWithFormat:@"%llu", (unsigned long long)n];
}

static void setText(NSTextField *field, NSString *text) {
    if (![field.stringValue isEqualToString:text]) field.stringValue = text;
}

static NSImage *symbolImage(NSString *name, CGFloat ptSize) {
    NSImageSymbolConfiguration *cfg = [NSImageSymbolConfiguration configurationWithPointSize:ptSize
                                                                                       weight:NSFontWeightMedium];
    NSImage *img = [[NSImage imageWithSystemSymbolName:name accessibilityDescription:nil] imageWithSymbolConfiguration:cfg];
    img.template = YES;
    return img;
}

// The image view remembers its symbol in its identifier, so an unchanged symbol is not rebuilt every tick.
static void setSymbol(NSImageView *view, NSString *name, CGFloat ptSize) {
    if ([view.identifier isEqualToString:name]) return;
    view.identifier = name;
    view.image = symbolImage(name, ptSize);
}

static NSString *formatWatts(double w) {
    return w >= 10.0 ? [NSString stringWithFormat:@"%.0f W", w] : [NSString stringWithFormat:@"%.1f W", w];
}

static NSImageView *makeSymbolView(NSString *symbolName, CGFloat ptSize, NSFontWeight weight, NSColor *tint) {
    NSImageSymbolConfiguration *cfg = [NSImageSymbolConfiguration configurationWithPointSize:ptSize weight:weight];
    NSImage *img = [[NSImage imageWithSystemSymbolName:symbolName accessibilityDescription:nil]
                    imageWithSymbolConfiguration:cfg];
    img.template = YES;
    NSImageView *iv = [[NSImageView alloc] initWithFrame:NSZeroRect];
    iv.image = img;
    iv.imageScaling = NSImageScaleProportionallyDown;
    iv.contentTintColor = tint;
    return iv;
}

#pragma mark - Flipped Layout Container

@interface ErhaiFlippedView : NSView
@end

@implementation ErhaiFlippedView
- (BOOL)isFlipped { return YES; }
@end

#pragma mark - Header Squircle Icon View

@interface ErhaiSquircleIconView : NSView
@end

@implementation ErhaiSquircleIconView {
    NSImageView *_symbolView;
}

- (instancetype)initWithFrame:(NSRect)frameRect symbolName:(NSString *)symbolName {
    self = [super initWithFrame:frameRect];
    if (!self) return nil;
    _symbolView = makeSymbolView(symbolName, 15.5, NSFontWeightMedium, [NSColor controlAccentColor]);
    _symbolView.frame = NSMakeRect(5.0, 5.0, frameRect.size.width - 10.0, frameRect.size.height - 10.0);
    [self addSubview:_symbolView];
    return self;
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect r = NSInsetRect(self.bounds, 0.5, 0.5);
    NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:r xRadius:9.0 yRadius:9.0];
    [[[NSColor controlAccentColor] colorWithAlphaComponent:0.16] setFill];
    [p fill];
    p.lineWidth = 0.5;
    [[[NSColor controlAccentColor] colorWithAlphaComponent:0.28] setStroke];
    [p stroke];
}

@end

#pragma mark - Hairline Divider & Status Dot Views

@interface ErhaiHairlineView : NSView
@end

@implementation ErhaiHairlineView
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    [bentoHairlineColor() setFill];
    NSRectFillUsingOperation(NSMakeRect(0, 0, self.bounds.size.width, 0.5), NSCompositingOperationSourceOver);
}
@end

@interface ErhaiDotView : NSView
@property (nonatomic, strong) NSColor *dotColor;
@end

@implementation ErhaiDotView
- (void)setDotColor:(NSColor *)dotColor {
    _dotColor = dotColor;
    [self setNeedsDisplay:YES];
}
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSBezierPath *p = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(self.bounds, 0.5, 0.5)];
    [(_dotColor ?: [NSColor systemGreenColor]) setFill];
    [p fill];
}
@end

#pragma mark - Bento Card View

@interface ErhaiBentoCardView : NSView
@property (nonatomic, copy, nullable) void (^onClick)(void);
@property (nonatomic, strong, nullable) NSColor *tintOverlayColor;
@end

@implementation ErhaiBentoCardView {
    NSTrackingArea *_trackingArea;
    BOOL _hovered;
    BOOL _pressed;
}

- (BOOL)isFlipped { return YES; }

- (NSView *)hitTest:(NSPoint)point {
    NSView *hit = [super hitTest:point];
    if (hit && self.onClick) {
        return self;
    }
    return hit;
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_trackingArea) [self removeTrackingArea:_trackingArea];
    if (!self.onClick) {
        _hovered = NO;
        return;
    }
    NSTrackingAreaOptions opts = NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect;
    _trackingArea = [[NSTrackingArea alloc] initWithRect:NSZeroRect options:opts owner:self userInfo:nil];
    [self addTrackingArea:_trackingArea];
}

- (void)setOnClick:(void (^)(void))onClick {
    _onClick = [onClick copy];
    [self updateTrackingAreas];
    [self setNeedsDisplay:YES];
}

- (void)mouseEntered:(NSEvent *)event {
    (void)event;
    if (!self.onClick) return;
    _hovered = YES;
    [self setNeedsDisplay:YES];
}

- (void)mouseExited:(NSEvent *)event {
    (void)event;
    _hovered = NO;
    _pressed = NO;
    [self setNeedsDisplay:YES];
}

- (void)mouseDown:(NSEvent *)event {
    if (!self.onClick) {
        [super mouseDown:event];
        return;
    }
    _pressed = YES;
    [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent *)event {
    if (!self.onClick) {
        [super mouseUp:event];
        return;
    }
    BOOL wasPressed = _pressed;
    _pressed = NO;
    NSPoint loc = [self convertPoint:event.locationInWindow fromView:nil];
    BOOL inside = NSPointInRect(loc, self.bounds);
    _hovered = inside;
    [self setNeedsDisplay:YES];
    if (wasPressed && inside && self.onClick) {
        self.onClick();
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect r = NSInsetRect(self.bounds, 0.5, 0.5);
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:r xRadius:kCardRadius yRadius:kCardRadius];
    [bentoCardFillColor(_hovered || _pressed) setFill];
    [path fill];

    if (self.tintOverlayColor) {
        [self.tintOverlayColor setFill];
        [path fill];
    }

    path.lineWidth = 0.5;
    [bentoHairlineColor() setStroke];
    [path stroke];
}

@end

#pragma mark - Circular Hover Icon Button

@interface ErhaiCircleIconButton : NSView
@property (nonatomic, assign) BOOL activeHighlight;
@property (nonatomic, copy, nullable) void (^onAction)(NSView *sender);
- (instancetype)initWithFrame:(NSRect)frame symbolName:(NSString *)symbolName pointSize:(CGFloat)ptSize;
@end

@implementation ErhaiCircleIconButton {
    NSImageView *_iconView;
    NSTrackingArea *_tracking;
    BOOL _hovered;
    BOOL _pressed;
}

- (BOOL)isFlipped { return YES; }

- (instancetype)initWithFrame:(NSRect)frame symbolName:(NSString *)symbolName pointSize:(CGFloat)ptSize {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    _iconView = makeSymbolView(symbolName, ptSize, NSFontWeightMedium, [NSColor secondaryLabelColor]);
    _iconView.frame = NSMakeRect(4.0, 4.0, frame.size.width - 8.0, frame.size.height - 8.0);
    [self addSubview:_iconView];
    return self;
}

- (void)setActiveHighlight:(BOOL)activeHighlight {
    _activeHighlight = activeHighlight;
    _iconView.contentTintColor = activeHighlight ? [NSColor controlAccentColor] : [NSColor secondaryLabelColor];
    [self setNeedsDisplay:YES];
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_tracking) [self removeTrackingArea:_tracking];
    NSTrackingAreaOptions opts = NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect;
    _tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect options:opts owner:self userInfo:nil];
    [self addTrackingArea:_tracking];
}

- (void)mouseEntered:(NSEvent *)e { (void)e; _hovered = YES; [self setNeedsDisplay:YES]; }
- (void)mouseExited:(NSEvent *)e  { (void)e; _hovered = NO; _pressed = NO; [self setNeedsDisplay:YES]; }
- (void)mouseDown:(NSEvent *)e    { (void)e; _pressed = YES; [self setNeedsDisplay:YES]; }

- (void)mouseUp:(NSEvent *)e {
    BOOL wasPressed = _pressed;
    _pressed = NO;
    NSPoint loc = [self convertPoint:e.locationInWindow fromView:nil];
    BOOL inside = NSPointInRect(loc, self.bounds);
    _hovered = inside;
    [self setNeedsDisplay:YES];
    if (wasPressed && inside && self.onAction) {
        self.onAction(self);
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!_activeHighlight && !_hovered && !_pressed) return;
    NSBezierPath *p = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(self.bounds, 0.5, 0.5)];
    if (_activeHighlight) {
        [[[NSColor controlAccentColor] colorWithAlphaComponent:(_pressed ? 0.28 : 0.18)] setFill];
    } else {
        [[[NSColor labelColor] colorWithAlphaComponent:(_pressed ? 0.14 : 0.08)] setFill];
    }
    [p fill];
}

@end

#pragma mark - Capsule Pill Badge / Clickable Pill Button

typedef NS_ENUM(NSInteger, ErhaiPillStyle) {
    ErhaiPillStyleNeutral = 0,
    ErhaiPillStyleCard,
    ErhaiPillStyleAccentSubtle,
    ErhaiPillStyleAccentSolid,
    ErhaiPillStyleFastCharge,
};

@interface ErhaiPillView : NSView
@property (nonatomic, copy) NSString *text;
@property (nonatomic, strong) NSFont *font;
@property (nonatomic, assign) ErhaiPillStyle pillStyle;
@property (nonatomic, assign) CGFloat cornerRadius;
@property (nonatomic, assign) CGFloat horizontalPadding;
@property (nonatomic, assign) BOOL enabled;
@property (nonatomic, copy, nullable) NSString *symbolName;
@property (nonatomic, copy, nullable) void (^onAction)(void);
- (CGFloat)fittedWidth;
@end

@implementation ErhaiPillView {
    NSTrackingArea *_tracking;
    BOOL _hovered;
    BOOL _pressed;
}

- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (!self) return nil;
    _text = @"";
    _font = [NSFont systemFontOfSize:10.5 weight:NSFontWeightMedium];
    _pillStyle = ErhaiPillStyleNeutral;
    _cornerRadius = 6.0;
    _horizontalPadding = 7.0;
    _enabled = YES;
    return self;
}

- (void)setText:(NSString *)text {
    if ([_text isEqualToString:text]) return;
    _text = [text copy];
    [self setNeedsDisplay:YES];
}

- (void)setPillStyle:(ErhaiPillStyle)pillStyle {
    if (_pillStyle == pillStyle) return;
    _pillStyle = pillStyle;
    [self setNeedsDisplay:YES];
}

- (void)setSymbolName:(NSString *)symbolName {
    if (_symbolName == symbolName || [_symbolName isEqualToString:symbolName]) return;
    _symbolName = [symbolName copy];
    [self setNeedsDisplay:YES];
}

- (void)setEnabled:(BOOL)enabled {
    if (_enabled == enabled) return;
    _enabled = enabled;
    [self setNeedsDisplay:YES];
}

- (CGFloat)fittedWidth {
    NSSize sz = [_text sizeWithAttributes:@{ NSFontAttributeName: _font }];
    CGFloat symExtra = _symbolName.length > 0 ? 15.0 : 0.0;
    return ceil(sz.width + symExtra + _horizontalPadding * 2.0 + 2.0);
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_tracking) [self removeTrackingArea:_tracking];
    if (!self.onAction) return;
    NSTrackingAreaOptions opts = NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect;
    _tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect options:opts owner:self userInfo:nil];
    [self addTrackingArea:_tracking];
}

- (void)setOnAction:(void (^)(void))onAction {
    _onAction = [onAction copy];
    [self updateTrackingAreas];
}

- (void)mouseEntered:(NSEvent *)e { (void)e; if (_enabled && _onAction) { _hovered = YES; [self setNeedsDisplay:YES]; } }
- (void)mouseExited:(NSEvent *)e  { (void)e; _hovered = NO; _pressed = NO; [self setNeedsDisplay:YES]; }

- (void)mouseDown:(NSEvent *)e {
    if (!_enabled || !_onAction) {
        [super mouseDown:e];
        return;
    }
    _pressed = YES;
    [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent *)e {
    if (!_enabled || !_onAction) {
        [super mouseUp:e];
        return;
    }
    BOOL wasPressed = _pressed;
    _pressed = NO;
    NSPoint loc = [self convertPoint:e.locationInWindow fromView:nil];
    BOOL inside = NSPointInRect(loc, self.bounds);
    _hovered = inside;
    [self setNeedsDisplay:YES];
    if (wasPressed && inside && _onAction) {
        _onAction();
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect r = NSInsetRect(self.bounds, 0.5, 0.5);
    NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:r xRadius:_cornerRadius yRadius:_cornerRadius];

    NSColor *fill = nil;
    NSColor *stroke = nil;
    NSColor *fg = nil;
    BOOL hi = _enabled && (_hovered || _pressed);

    switch (_pillStyle) {
        case ErhaiPillStyleCard:
            fill = bentoCardFillColor(hi);
            stroke = bentoHairlineColor();
            fg = _enabled ? [NSColor labelColor] : [NSColor tertiaryLabelColor];
            break;
        case ErhaiPillStyleAccentSolid:
            fill = [[NSColor controlAccentColor] colorWithAlphaComponent:(_pressed ? 0.82 : (hi ? 0.92 : 1.0))];
            fg = [NSColor whiteColor];
            break;
        case ErhaiPillStyleAccentSubtle:
            fill = [[NSColor controlAccentColor] colorWithAlphaComponent:(_pressed ? 0.26 : (hi ? 0.20 : 0.13))];
            stroke = [[NSColor controlAccentColor] colorWithAlphaComponent:0.25];
            fg = [NSColor controlAccentColor];
            break;
        case ErhaiPillStyleFastCharge: {
            NSAppearance *app = [NSAppearance currentDrawingAppearance] ?: [NSApp effectiveAppearance];
            BOOL dark = isDarkAppearance(app);
            NSColor *fastBase = dark ? [NSColor systemMintColor] : [NSColor systemTealColor];
            fill = [fastBase colorWithAlphaComponent:0.16];
            stroke = [fastBase colorWithAlphaComponent:0.34];
            fg = fastBase;
            break;
        }
        case ErhaiPillStyleNeutral:
        default:
            fill = [[NSColor labelColor] colorWithAlphaComponent:(_pressed ? 0.14 : (hi ? 0.10 : 0.065))];
            stroke = [[NSColor separatorColor] colorWithAlphaComponent:0.35];
            fg = _enabled ? [NSColor labelColor] : [NSColor tertiaryLabelColor];
            break;
    }

    if (fill) { [fill setFill]; [p fill]; }
    if (stroke) { p.lineWidth = 0.5; [stroke setStroke]; [p stroke]; }

    NSMutableParagraphStyle *ps = [[NSMutableParagraphStyle alloc] init];
    ps.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary<NSAttributedStringKey, id> *attrs = @{
        NSFontAttributeName: _font,
        NSForegroundColorAttributeName: fg,
        NSParagraphStyleAttributeName: ps,
    };
    NSSize textSz = [_text sizeWithAttributes:attrs];
    CGFloat symW = 0.0;
    NSImage *symImg = nil;
    if (_symbolName.length > 0) {
        NSImageSymbolConfiguration *cfg =
            [NSImageSymbolConfiguration configurationWithPointSize:_font.pointSize - 0.5 weight:NSFontWeightSemibold];
        symImg = [[NSImage imageWithSystemSymbolName:_symbolName accessibilityDescription:nil]
                  imageWithSymbolConfiguration:cfg];
        if (symImg) symW = symImg.size.width + 3.5;
    }

    CGFloat availW = MAX(4.0, self.bounds.size.width - _horizontalPadding * 2.0);
    CGFloat maxTextW = MAX(2.0, availW - symW);
    CGFloat drawTextW = MIN(ceil(textSz.width), maxTextW);
    CGFloat contentW = symW + drawTextW;
    CGFloat startX = _horizontalPadding + (availW - contentW) * 0.5;

    if (symImg) {
        NSSize isz = symImg.size;
        NSRect ir = NSMakeRect(startX, (self.bounds.size.height - isz.height) * 0.5, isz.width, isz.height);
        NSImage *tinted = [NSImage imageWithSize:isz flipped:NO drawingHandler:^BOOL(NSRect dst) {
            [symImg drawInRect:dst fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0];
            [fg setFill];
            NSRectFillUsingOperation(dst, NSCompositingOperationSourceAtop);
            return YES;
        }];
        [tinted drawInRect:ir];
        startX += symW;
    }
    CGFloat ty = (self.bounds.size.height - textSz.height) * 0.5;
    [_text drawInRect:NSMakeRect(startX, ty, drawTextW, ceil(textSz.height)) withAttributes:attrs];
}

@end

#pragma mark - Smooth CoreGraphics Area Sparkline View

@interface ErhaiSparklineView : NSView
@property (nonatomic, strong) NSColor *primaryColor;
@property (nonatomic, strong, nullable) NSColor *secondaryColor;
- (void)setPrimarySamples:(const double *)samples count:(unsigned)count maxScale:(double)maxScale;
- (void)setPrimarySamples:(const double *)primary
                secondary:(const double *)secondary
                    count:(unsigned)count
                 maxScale:(double)maxScale;
@end

@implementation ErhaiSparklineView {
    double _primary[kErhaiSparklineCap];
    double _secondary[kErhaiSparklineCap];
    unsigned _count;
    BOOL _hasSecondary;
    double _maxScale;
}

- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (!self) return nil;
    _primaryColor = [NSColor controlAccentColor];
    _maxScale = 100.0;
    return self;
}

- (void)setPrimarySamples:(const double *)samples count:(unsigned)count maxScale:(double)maxScale {
    _hasSecondary = NO;
    _count = count > kErhaiSparklineCap ? kErhaiSparklineCap : count;
    if (samples && _count > 0) {
        memcpy(_primary, samples, (size_t)_count * sizeof(double));
    }
    _maxScale = (isfinite(maxScale) && maxScale > 1.0) ? maxScale : 100.0;
    [self setNeedsDisplay:YES];
}

- (void)setPrimarySamples:(const double *)primary
                secondary:(const double *)secondary
                    count:(unsigned)count
                 maxScale:(double)maxScale {
    _hasSecondary = (secondary != NULL);
    _count = count > kErhaiSparklineCap ? kErhaiSparklineCap : count;
    if (primary && _count > 0) {
        memcpy(_primary, primary, (size_t)_count * sizeof(double));
    }
    if (secondary && _count > 0) {
        memcpy(_secondary, secondary, (size_t)_count * sizeof(double));
    }
    _maxScale = (isfinite(maxScale) && maxScale > 1.0) ? maxScale : 65536.0;
    [self setNeedsDisplay:YES];
}

static void buildNormalizedPoints(const double *src, unsigned count, double maxScale,
                                  NSRect plotRect, CGPoint outPts[kErhaiSparklineCap]) {
    double lead = (count > 0) ? src[0] : 0.0;
    unsigned padCount = kErhaiSparklineCap - count;
    for (unsigned i = 0; i < kErhaiSparklineCap; ++i) {
        double v = (i < padCount) ? lead : src[i - padCount];
        if (!isfinite(v) || v < 0.0) v = 0.0;
        double norm = maxScale > 0.0 ? (v / maxScale) : 0.0;
        if (norm < 0.0) norm = 0.0;
        if (norm > 1.0) norm = 1.0;
        CGFloat x = plotRect.origin.x + ((CGFloat)i / (CGFloat)(kErhaiSparklineCap - 1)) * plotRect.size.width;
        CGFloat y = plotRect.origin.y + (CGFloat)norm * plotRect.size.height;
        outPts[i] = CGPointMake(x, y);
    }
}

static void appendSmoothCurve(CGContextRef ctx, const CGPoint pts[kErhaiSparklineCap]) {
    CGContextMoveToPoint(ctx, pts[0].x, pts[0].y);
    for (unsigned i = 1; i + 1 < kErhaiSparklineCap; ++i) {
        CGFloat midX = (pts[i].x + pts[i + 1].x) * 0.5;
        CGFloat midY = (pts[i].y + pts[i + 1].y) * 0.5;
        CGContextAddQuadCurveToPoint(ctx, pts[i].x, pts[i].y, midX, midY);
    }
    CGPoint prev = pts[kErhaiSparklineCap - 2];
    CGPoint last = pts[kErhaiSparklineCap - 1];
    CGContextAddQuadCurveToPoint(ctx, prev.x, prev.y, last.x, last.y);
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = self.bounds;
    NSBezierPath *track = [NSBezierPath bezierPathWithRoundedRect:b xRadius:4.5 yRadius:4.5];
    [[[NSColor labelColor] colorWithAlphaComponent:0.038] setFill];
    [track fill];

    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (!ctx) return;

    CGContextSaveGState(ctx);
    [track addClip];

    // Subtle 50% horizontal reference hairline.
    [[[NSColor separatorColor] colorWithAlphaComponent:0.20] setStroke];
    NSBezierPath *midLine = [NSBezierPath bezierPath];
    CGFloat midY = floor(b.size.height * 0.5) + 0.5;
    [midLine moveToPoint:NSMakePoint(2.0, midY)];
    [midLine lineToPoint:NSMakePoint(b.size.width - 2.0, midY)];
    midLine.lineWidth = 0.5;
    [midLine stroke];

    NSRect plot = NSMakeRect(2.5, 2.5, b.size.width - 5.5, b.size.height - 5.5);
    if (plot.size.width <= 4.0 || plot.size.height <= 4.0) {
        CGContextRestoreGState(ctx);
        return;
    }

    if (_hasSecondary && _secondaryColor) {
        CGPoint secPts[kErhaiSparklineCap];
        buildNormalizedPoints(_secondary, _count, _maxScale, plot, secPts);
        CGContextSaveGState(ctx);
        CGContextBeginPath(ctx);
        appendSmoothCurve(ctx, secPts);
        CGContextSetStrokeColorWithColor(ctx, [[_secondaryColor colorWithAlphaComponent:0.78] CGColor]);
        CGContextSetLineWidth(ctx, 1.25);
        CGContextSetLineCap(ctx, kCGLineCapRound);
        CGContextSetLineJoin(ctx, kCGLineJoinRound);
        CGContextStrokePath(ctx);
        CGContextRestoreGState(ctx);
    }

    CGPoint pts[kErhaiSparklineCap];
    buildNormalizedPoints(_primary, _count, _maxScale, plot, pts);
    NSColor *pColor = _primaryColor ?: [NSColor controlAccentColor];

    // Area gradient fill under primary curve.
    CGContextSaveGState(ctx);
    CGContextBeginPath(ctx);
    appendSmoothCurve(ctx, pts);
    CGContextAddLineToPoint(ctx, pts[kErhaiSparklineCap - 1].x, 0.0);
    CGContextAddLineToPoint(ctx, pts[0].x, 0.0);
    CGContextClosePath(ctx);
    CGContextClip(ctx);

    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    NSColor *topC = [[pColor colorWithAlphaComponent:0.25] colorUsingColorSpace:[NSColorSpace deviceRGBColorSpace]]
        ?: [NSColor colorWithDeviceRed:0.2 green:0.5 blue:1.0 alpha:0.25];
    NSColor *botC = [[pColor colorWithAlphaComponent:0.02] colorUsingColorSpace:[NSColorSpace deviceRGBColorSpace]]
        ?: [NSColor colorWithDeviceRed:0.2 green:0.5 blue:1.0 alpha:0.02];
    const void *vals[2] = { topC.CGColor, botC.CGColor };
    CFArrayRef colors = CFArrayCreate(kCFAllocatorDefault, vals, 2, &kCFTypeArrayCallBacks);
    const CGFloat locs[2] = { 0.0, 1.0 };
    CGGradientRef grad = CGGradientCreateWithColors(cs, colors, locs);
    if (grad) {
        CGContextDrawLinearGradient(ctx, grad, CGPointMake(0, b.size.height), CGPointMake(0, 0), 0);
        CGGradientRelease(grad);
    }
    if (colors) CFRelease(colors);
    CGColorSpaceRelease(cs);
    CGContextRestoreGState(ctx);

    // Crisp 1.5 pt primary curve stroke + live endpoint dot.
    CGContextBeginPath(ctx);
    appendSmoothCurve(ctx, pts);
    CGContextSetStrokeColorWithColor(ctx, pColor.CGColor);
    CGContextSetLineWidth(ctx, 1.5);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);
    CGContextStrokePath(ctx);

    CGPoint last = pts[kErhaiSparklineCap - 1];
    CGContextSetFillColorWithColor(ctx, pColor.CGColor);
    CGContextFillEllipseInRect(ctx, CGRectMake(last.x - 2.0, last.y - 2.0, 4.0, 4.0));

    CGContextRestoreGState(ctx);
}

@end

#pragma mark - Capsule Progress Bar Views (Memory & Battery)

@interface ErhaiCapsuleBarView : NSView
@property (nonatomic, assign) double primaryFraction;
@property (nonatomic, assign) double secondaryFraction;
@property (nonatomic, strong) NSColor *barColor;
@end

@implementation ErhaiCapsuleBarView

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = self.bounds;
    CGFloat r = b.size.height * 0.5;
    NSBezierPath *capsule = [NSBezierPath bezierPathWithRoundedRect:b xRadius:r yRadius:r];
    [subtleTrackColor() setFill];
    [capsule fill];

    double p = _primaryFraction;
    double s = _secondaryFraction;
    if (!isfinite(p) || p < 0.0) p = 0.0;
    if (!isfinite(s) || s < 0.0) s = 0.0;
    if (p > 1.0) p = 1.0;
    if (p + s > 1.0) s = 1.0 - p;
    if (p <= 0.0 && s <= 0.0) return;

    [NSGraphicsContext saveGraphicsState];
    [capsule addClip];
    NSColor *c = _barColor ?: [NSColor systemGreenColor];
    CGFloat totalW = (CGFloat)(p + s) * b.size.width;
    if (totalW > 0.0 && totalW < b.size.height) totalW = b.size.height;
    CGFloat primW = (CGFloat)p * b.size.width;
    if (s > 0.002) {
        [[c colorWithAlphaComponent:0.45] setFill];
        NSRectFillUsingOperation(NSMakeRect(0, 0, totalW, b.size.height), NSCompositingOperationSourceOver);
    }
    if (p > 0.0) {
        CGFloat drawW = s > 0.002 ? primW : totalW;
        [c setFill];
        NSRectFillUsingOperation(NSMakeRect(0, 0, drawW, b.size.height), NSCompositingOperationSourceOver);
    }
    [NSGraphicsContext restoreGraphicsState];
}

@end

#pragma mark - Detail List (key/value rows that hide individually)

@interface ErhaiDetailList : ErhaiFlippedView
// keyWidth is the least width of the key column; a longer key takes what it needs from the value.
- (NSTextField *)addRowWithKey:(NSString *)key keyWidth:(CGFloat)keyWidth fontSize:(CGFloat)fontSize;
- (void)setKey:(NSString *)key ofRow:(NSTextField *)value;
- (void)setRow:(NSTextField *)value hidden:(BOOL)hidden;
// Lays the visible rows out below a hairline and returns the height, 0 when no row is visible.
- (CGFloat)layoutWithWidth:(CGFloat)width inset:(CGFloat)inset;
@end

@implementation ErhaiDetailList {
    ErhaiHairlineView *_line;
    NSMutableArray<NSTextField *> *_keys;
    NSMutableArray<NSTextField *> *_values;
    NSMutableArray<NSNumber *> *_keyWidths;
    CGFloat _width;
    CGFloat _inset;
}

- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (!self) return nil;
    _line = [[ErhaiHairlineView alloc] initWithFrame:NSZeroRect];
    [self addSubview:_line];
    _keys = [NSMutableArray array];
    _values = [NSMutableArray array];
    _keyWidths = [NSMutableArray array];
    return self;
}

- (NSTextField *)addRowWithKey:(NSString *)key keyWidth:(CGFloat)keyWidth fontSize:(CGFloat)fontSize {
    NSTextField *k = makeLabel([NSFont systemFontOfSize:fontSize weight:NSFontWeightRegular],
                               [NSColor tertiaryLabelColor], NSTextAlignmentLeft);
    k.stringValue = key;
    NSTextField *v = makeLabel([NSFont monospacedDigitSystemFontOfSize:fontSize weight:NSFontWeightMedium],
                               [NSColor secondaryLabelColor], NSTextAlignmentRight);
    v.stringValue = @"--";
    [self addSubview:k];
    [self addSubview:v];
    [_keys addObject:k];
    [_values addObject:v];
    [_keyWidths addObject:@(keyWidth)];
    return v;
}

- (void)setKey:(NSString *)key ofRow:(NSTextField *)value {
    NSUInteger i = [_values indexOfObjectIdenticalTo:value];
    if ([_keys[i].stringValue isEqualToString:key]) return;
    _keys[i].stringValue = key;
    [self placeRow:i y:value.frame.origin.y];
}

- (void)setRow:(NSTextField *)value hidden:(BOOL)hidden {
    value.hidden = hidden;
    _keys[[_values indexOfObjectIdenticalTo:value]].hidden = hidden;
}

- (void)placeRow:(NSUInteger)i y:(CGFloat)y {
    CGFloat kw = MAX(_keyWidths[i].doubleValue, labelWidth(_keys[i], _keys[i].stringValue));
    _keys[i].frame = NSMakeRect(_inset, y, kw, 14.0);
    _values[i].frame = NSMakeRect(_inset + kw + 2.0, y, _width - 2.0 * _inset - kw - 2.0, 14.0);
}

- (CGFloat)layoutWithWidth:(CGFloat)width inset:(CGFloat)inset {
    _width = width;
    _inset = inset;
    CGFloat y = 6.0;
    for (NSUInteger i = 0; i < _values.count; ++i) {
        if (_values[i].hidden) continue;
        [self placeRow:i y:y];
        y += 17.0;
    }
    if (y == 6.0) return 0.0;
    _line.frame = NSMakeRect(inset, 0, width - 2.0 * inset, 1.0);
    return y + 1.0;
}

@end

#pragma mark - Quick Control Tile

@interface ErhaiControlTile : ErhaiBentoCardView
@property (nonatomic, strong) ErhaiControl *control;
- (void)refresh;
@end

@implementation ErhaiControlTile {
    ErhaiDotView *_circle;
    NSImageView *_icon;
    NSTextField *_title;
    NSTextField *_subtitle;
}

- (instancetype)initWithControl:(ErhaiControl *)control {
    self = [super initWithFrame:NSMakeRect(0, 0, kTileWidth, 40.0)];
    if (!self) return nil;
    _control = control;
    _circle = [[ErhaiDotView alloc] initWithFrame:NSMakeRect(8.0, 7.0, 26.0, 26.0)];
    [self addSubview:_circle];
    _icon = [[NSImageView alloc] initWithFrame:NSMakeRect(13.0, 12.0, 16.0, 16.0)];
    _icon.imageScaling = NSImageScaleProportionallyDown;
    [self addSubview:_icon];
    _title = makeLabel([NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium], [NSColor labelColor],
                       NSTextAlignmentLeft);
    _title.stringValue = control.label;
    [self addSubview:_title];
    _subtitle = makeLabel([NSFont systemFontOfSize:10.0 weight:NSFontWeightRegular], [NSColor secondaryLabelColor],
                          NSTextAlignmentLeft);
    [self addSubview:_subtitle];
    __weak typeof(self) weakSelf = self;
    self.onClick = ^{
        [weakSelf.control toggle];
    };
    return self;
}

- (void)setFrame:(NSRect)frame {
    [super setFrame:frame];
    _title.frame = NSMakeRect(40.0, 5.0, frame.size.width - 46.0, 16.0);
    _subtitle.frame = NSMakeRect(40.0, 21.0, frame.size.width - 46.0, 14.0);
}

- (void)refresh {
    ErhaiControlState state = _control.state;
    setSymbol(_icon, _control.symbol, 12.5);
    BOOL on = state == ErhaiControlOn;
    _icon.contentTintColor = on ? [NSColor whiteColor] : [NSColor labelColor];
    _circle.dotColor = on ? [NSColor controlAccentColor] : [[NSColor labelColor] colorWithAlphaComponent:0.1];
    switch (state) {
        case ErhaiControlOn:
            setText(_subtitle, LPop(@"control.on"));
            _subtitle.textColor = [NSColor secondaryLabelColor];
            break;
        case ErhaiControlOff:
            setText(_subtitle, LPop(@"control.off"));
            _subtitle.textColor = [NSColor secondaryLabelColor];
            break;
        case ErhaiControlNeedsAuthorization:
            setText(_subtitle, LPop(@"control.needsAuth"));
            _subtitle.textColor = [NSColor systemOrangeColor];
            break;
    }
    self.toolTip = state == ErhaiControlNeedsAuthorization ? LPop(@"control.needsAuth.tip") : nil;
}

@end

// Rows of items at least half the width wide; with fill, each row is stretched to the full width.
static CGFloat flowLayout(NSArray<NSView *> *views, CGFloat width, CGFloat itemHeight, CGFloat gap, CGFloat originY,
                          BOOL fill, CGFloat (^fittedWidth)(NSView *)) {
    CGFloat minWidth = floor((width - gap) / 2.0);
    CGFloat y = originY;
    NSUInteger i = 0;
    while (i < views.count) {
        NSUInteger start = i;
        CGFloat used = 0.0;
        while (i < views.count) {
            CGFloat w = MIN(width, MAX(minWidth, fittedWidth(views[i])));
            CGFloat next = used + (i > start ? gap : 0.0) + w;
            if (i > start && next > width) break;
            used = next;
            ++i;
        }
        NSUInteger n = i - start;
        CGFloat each = fill ? floor((width - gap * (CGFloat)(n - 1)) / (CGFloat)n) : minWidth;
        CGFloat x = 0.0;
        for (NSUInteger j = start; j < i; ++j) {
            CGFloat w = fill && j + 1 == i ? width - x : each;
            views[j].frame = NSMakeRect(x, y, w, itemHeight);
            x += w + gap;
        }
        y += itemHeight + gap;
    }
    return views.count ? y - gap - originY : 0.0;
}

#pragma mark - ErhaiStatusPopoverController

@implementation ErhaiPanelModel
@end

@implementation ErhaiStatusPopoverController {
    ErhaiPanelModel *_model;
    ErhaiStatusPrefs _prefs;

    NSArray<ErhaiBootTarget *> *_bootTargets;
    NSString *_pendingText;
    NSMutableDictionary<NSString *, ErhaiPillView *> *_bootButtons;
    ErhaiUpdateState _toolState;
    NSString *_toolLatest;
    ErhaiUpdateState _platformState;
    NSString *_platformLatest;
    BOOL _batteryInstalled;
    unsigned _clusterRows;
    ErhaiAvailable _available;
    CGFloat _powerRowY;

    NSVisualEffectView *_effectView;
    ErhaiFlippedView *_container;

    ErhaiFlippedView *_headerRow;
    NSTextField *_titleLabel;
    NSTextField *_macOSField;
    ErhaiPillView *_platformPill;
    ErhaiCircleIconButton *_expandHeaderBtn;
    ErhaiCircleIconButton *_customizeBtn;
    ErhaiCircleIconButton *_moreBtn;

    ErhaiFlippedView *_footerRow;
    ErhaiPillView *_toolPill;
    ErhaiPillView *_authorPill;

    ErhaiFlippedView *_dashboardGroup;
    ErhaiBentoCardView *_emptyHintCard;
    ErhaiFlippedView *_controlsGroup;
    NSArray<ErhaiControlTile *> *_tiles;

    ErhaiFlippedView *_computeRow;
    ErhaiBentoCardView *_cpuCard;
    NSTextField *_cpuPctLabel;
    ErhaiSparklineView *_cpuSparkView;
    NSTextField *_cpuFreqLabel;
    ErhaiDetailList *_cpuDetail;
    NSTextField *_cpuKvLoadVal;
    NSTextField *_cpuKvSplitVal;
    NSTextField *_cpuKvCluster[kErhaiMaxClusters];

    ErhaiBentoCardView *_memCard;
    NSImageView *_memSymbolView;
    NSTextField *_memPctLabel;
    ErhaiCapsuleBarView *_memBarView;
    NSTextField *_memUsedLabel;
    ErhaiDotView *_memPressureDot;
    NSTextField *_memPressureLabel;
    ErhaiDetailList *_memDetail;
    NSTextField *_memKvAppVal;
    NSTextField *_memKvWiredVal;
    NSTextField *_memKvCompVal;
    NSTextField *_memKvAvailSwapVal;

    ErhaiBentoCardView *_netCard;
    NSImageView *_netSymbolView;
    NSTextField *_netTitleLabel;
    ErhaiPillView *_netKindPill;
    NSTextField *_netSessionLabel;
    NSTextField *_netDownValueLabel;
    NSTextField *_netUpValueLabel;
    ErhaiSparklineView *_netSparkView;
    ErhaiDetailList *_netDetail;
    NSTextField *_netKvIfaceVal;
    NSTextField *_netKvPacketsVal;

    ErhaiBentoCardView *_powerCard;
    NSImageView *_powerSymbolView;
    NSTextField *_powerStateLabel;
    ErhaiPillView *_powerBadgePill;
    ErhaiCapsuleBarView *_powerBarView;
    NSTextField *_powerTimeLabel;
    ErhaiDotView *_thermalDot;
    NSTextField *_thermalLabel;
    ErhaiDetailList *_powerDetail;
    NSTextField *_powerKvInVal;
    NSTextField *_powerKvBattSysVal;
    NSTextField *_powerKvThermVal;

    ErhaiBentoCardView *_hwCard;
    ErhaiDetailList *_hwDetail;
    NSTextField *_hwKvGpuVal;
    NSTextField *_hwKvDisplayVal;
    NSTextField *_hwKvStorageVal;
    NSTextField *_hwKvSysVal;

    ErhaiPillView *_expandToggleBtn;

    ErhaiBentoCardView *_switchCard;
    ErhaiFlippedView *_pendingBanner;
    NSTextField *_pendingLabel;
    ErhaiPillView *_pendingCancelPill;

    ErhaiFlippedView *_customizeGroup;
    ErhaiBentoCardView *_custBarCard;
    ErhaiBentoCardView *_custPanelCard;
    ErhaiBentoCardView *_custControlsCard;
    ErhaiBentoCardView *_custGeneralCard;
    NSTextField *_profileLabel;
    ErhaiPillView *_resetBtn;
    ErhaiPillView *_doneBtn;
    NSButton *_chkBarCpu;
    NSButton *_chkBarMem;
    NSButton *_chkBarNetwork;
    NSButton *_chkBarPower;
    NSButton *_chkBarPowerBatt;
    NSSegmentedControl *_segNetStyle;
    NSButton *_chkPanelCompute;
    NSButton *_chkPanelNetwork;
    NSButton *_chkPanelPower;
    NSButton *_chkPanelSwitch;
    NSButton *_chkPanelExpandDefault;
    NSMutableArray<NSButton *> *_chkControlPanel;
    NSMutableArray<NSButton *> *_chkControlBar;
    NSSegmentedControl *_segRefresh;
    NSButton *_chkLaunchAtLogin;
}

- (instancetype)initWithModel:(ErhaiPanelModel *)model prefs:(ErhaiStatusPrefs)prefs {
    self = [super initWithNibName:nil bundle:nil];
    if (!self) return nil;
    _model = model;
    _prefs = prefs;
    _expandAllDetails = prefs.expandAllDetails;
    _batteryInstalled = YES;
    _bootButtons = [NSMutableDictionary dictionary];
    return self;
}

- (void)loadView {
    NSRect initRect = NSMakeRect(0, 0, kPopoverWidth, 430.0);
    _effectView = [[NSVisualEffectView alloc] initWithFrame:initRect];
    _effectView.material = NSVisualEffectMaterialPopover;
    _effectView.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    _effectView.state = NSVisualEffectStateActive;

    _container = [[ErhaiFlippedView alloc] initWithFrame:initRect];
    _container.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [_effectView addSubview:_container];

    [self buildHeaderRow];
    [self buildFooterRow];
    [self buildDashboardViews];
    [self buildCustomizeViews];
    [self syncCustomizeControlsFromPrefs];
    [self refreshHeader];
    [self refreshFooter];
    [self updateControls];

    self.view = _effectView;
    [self relayoutPopover];
}

#pragma mark - UI Construction

- (ErhaiCircleIconButton *)headerButton:(NSString *)symbol x:(CGFloat)x size:(CGFloat)size tip:(NSString *)tip {
    ErhaiCircleIconButton *b = [[ErhaiCircleIconButton alloc] initWithFrame:NSMakeRect(x, 6.0, 26.0, 26.0)
                                                                 symbolName:symbol
                                                                  pointSize:size];
    b.toolTip = LPop(tip);
    [_headerRow addSubview:b];
    return b;
}

- (void)buildHeaderRow {
    _headerRow = [[ErhaiFlippedView alloc] initWithFrame:NSMakeRect(kPadX, 12.0, kInnerWidth, 38.0)];
    [_container addSubview:_headerRow];

    ErhaiSquircleIconView *squircle =
        [[ErhaiSquircleIconView alloc] initWithFrame:NSMakeRect(0, 2.0, 34.0, 34.0) symbolName:_model.deviceSymbol];
    [_headerRow addSubview:squircle];

    _titleLabel = makeLabel([NSFont systemFontOfSize:13.5 weight:NSFontWeightSemibold],
                            [NSColor labelColor], NSTextAlignmentLeft);
    _titleLabel.stringValue = _model.deviceName;
    [_headerRow addSubview:_titleLabel];

    _macOSField = makeLabel([NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular],
                            [NSColor secondaryLabelColor], NSTextAlignmentLeft);
    _macOSField.stringValue = _model.macOSLabel;
    [_headerRow addSubview:_macOSField];

    __weak typeof(self) weakSelf = self;
    if (_model.platformVersion) {
        _platformPill = [[ErhaiPillView alloc] initWithFrame:NSMakeRect(0, 0, 60.0, 16.0)];
        _platformPill.font = [NSFont monospacedDigitSystemFontOfSize:10.0 weight:NSFontWeightMedium];
        _platformPill.cornerRadius = 5.5;
        _platformPill.horizontalPadding = 6.0;
        _platformPill.onAction = ^{
            [weakSelf.delegate popoverRequestShowPlatformChangelog];
        };
        [_headerRow addSubview:_platformPill];
    }

    _expandHeaderBtn = [self headerButton:@"arrow.up.left.and.arrow.down.right" x:kInnerWidth - 86.0 size:11.5
                                      tip:@"header.expand.tip"];
    _expandHeaderBtn.activeHighlight = _expandAllDetails;
    _expandHeaderBtn.onAction = ^(NSView *sender) {
        (void)sender;
        ErhaiStatusPopoverController *s = weakSelf;
        s.expandAllDetails = !s.expandAllDetails;
    };
    _customizeBtn = [self headerButton:@"slider.horizontal.3" x:kInnerWidth - 56.0 size:12.5
                                   tip:@"header.customize.tip"];
    _customizeBtn.onAction = ^(NSView *sender) {
        (void)sender;
        ErhaiStatusPopoverController *s = weakSelf;
        s.customizeMode = !s.customizeMode;
    };
    _moreBtn = [self headerButton:@"ellipsis.circle" x:kInnerWidth - 26.0 size:13.5 tip:@"header.more.tip"];
    _moreBtn.onAction = ^(NSView *sender) {
        [weakSelf.delegate popoverRequestShowAdminMenuFromView:sender];
    };
}

- (void)buildFooterRow {
    _footerRow = [[ErhaiFlippedView alloc] initWithFrame:NSMakeRect(kPadX, 0, kInnerWidth, 18.0)];
    [_container addSubview:_footerRow];
    __weak typeof(self) weakSelf = self;

    _toolPill = [[ErhaiPillView alloc] initWithFrame:NSMakeRect(0, 1.0, 120.0, 16.0)];
    _toolPill.font = [NSFont monospacedDigitSystemFontOfSize:10.0 weight:NSFontWeightMedium];
    _toolPill.cornerRadius = 5.5;
    _toolPill.horizontalPadding = 6.0;
    _toolPill.onAction = ^{
        [weakSelf.delegate popoverRequestShowToolChangelog];
    };
    [_footerRow addSubview:_toolPill];

    _authorPill = [[ErhaiPillView alloc] initWithFrame:NSMakeRect(0, 1.0, 74.0, 16.0)];
    _authorPill.text = @"@yzddmr6";
    _authorPill.font = [NSFont systemFontOfSize:10.5 weight:NSFontWeightMedium];
    _authorPill.pillStyle = ErhaiPillStyleAccentSubtle;
    _authorPill.cornerRadius = 5.5;
    _authorPill.horizontalPadding = 6.0;
    _authorPill.onAction = ^{
        [weakSelf.delegate popoverRequestOpenToolProject];
    };
    [_footerRow addSubview:_authorPill];
}

- (NSTextField *)cardTitle:(NSString *)key in:(NSView *)card x:(CGFloat)x width:(CGFloat)width {
    NSTextField *t = makeLabel([NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium],
                               [NSColor secondaryLabelColor], NSTextAlignmentLeft);
    t.stringValue = LPop(key);
    t.frame = NSMakeRect(x, 10.0, width, 16.0);
    [card addSubview:t];
    return t;
}

- (void)buildDashboardViews {
    _dashboardGroup = [[ErhaiFlippedView alloc] initWithFrame:NSMakeRect(kPadX, 60.0, kInnerWidth, 340.0)];
    [_container addSubview:_dashboardGroup];
    __weak typeof(self) weakSelf = self;

    _controlsGroup = [[ErhaiFlippedView alloc] initWithFrame:NSMakeRect(0, 0, kInnerWidth, 40.0)];
    NSMutableArray *tiles = [NSMutableArray array];
    for (ErhaiControl *control in _model.controls) {
        ErhaiControlTile *tile = [[ErhaiControlTile alloc] initWithControl:control];
        [_controlsGroup addSubview:tile];
        [tiles addObject:tile];
    }
    _tiles = tiles;
    [_dashboardGroup addSubview:_controlsGroup];

    _emptyHintCard = [[ErhaiBentoCardView alloc] initWithFrame:NSMakeRect(0, 0, kInnerWidth, 58.0)];
    NSTextField *emptyLbl = makeLabel([NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular],
                                      [NSColor secondaryLabelColor], NSTextAlignmentCenter);
    emptyLbl.stringValue = LPop(@"panel.empty.hint");
    emptyLbl.frame = NSMakeRect(12.0, 20.0, kInnerWidth - 24.0, 18.0);
    [_emptyHintCard addSubview:emptyLbl];
    _emptyHintCard.onClick = ^{
        weakSelf.customizeMode = YES;
    };
    [_dashboardGroup addSubview:_emptyHintCard];

    // CPU and memory tiles
    _computeRow = [[ErhaiFlippedView alloc] initWithFrame:NSMakeRect(0, 0, kInnerWidth, 88.0)];
    [_dashboardGroup addSubview:_computeRow];

    _cpuCard = [[ErhaiBentoCardView alloc] initWithFrame:NSMakeRect(0, 0, kTileWidth, 88.0)];
    [_computeRow addSubview:_cpuCard];
    NSImageView *cpuSym = makeSymbolView(@"cpu", 12.0, NSFontWeightMedium, [NSColor controlAccentColor]);
    cpuSym.frame = NSMakeRect(11.0, 11.0, 15.0, 15.0);
    [_cpuCard addSubview:cpuSym];
    [self cardTitle:@"panel.cpu.title" in:_cpuCard x:29.0 width:66.0];
    _cpuPctLabel = makeLabel([NSFont monospacedDigitSystemFontOfSize:16.5 weight:NSFontWeightBold],
                             [NSColor labelColor], NSTextAlignmentRight);
    _cpuPctLabel.stringValue = @"--";
    _cpuPctLabel.frame = NSMakeRect(96.0, 7.0, 57.0, 21.0);
    [_cpuCard addSubview:_cpuPctLabel];
    _cpuSparkView = [[ErhaiSparklineView alloc] initWithFrame:NSMakeRect(11.0, 33.0, 142.0, 26.0)];
    _cpuSparkView.primaryColor = [NSColor controlAccentColor];
    [_cpuCard addSubview:_cpuSparkView];
    _cpuFreqLabel = makeLabel([NSFont monospacedDigitSystemFontOfSize:10.5 weight:NSFontWeightRegular],
                              [NSColor secondaryLabelColor], NSTextAlignmentLeft);
    _cpuFreqLabel.frame = NSMakeRect(11.0, 64.0, 142.0, 15.0);
    [_cpuCard addSubview:_cpuFreqLabel];
    _cpuDetail = [[ErhaiDetailList alloc] initWithFrame:NSMakeRect(0, 86.0, kTileWidth, 74.0)];
    _cpuKvLoadVal = [_cpuDetail addRowWithKey:LPop(@"panel.cpu.kv.load") keyWidth:26.0 fontSize:10.0];
    _cpuKvSplitVal = [_cpuDetail addRowWithKey:LPop(@"panel.cpu.kv.split") keyWidth:26.0 fontSize:10.0];
    for (unsigned i = 0; i < kErhaiMaxClusters; ++i) {
        _cpuKvCluster[i] = [_cpuDetail addRowWithKey:@"" keyWidth:26.0 fontSize:10.0];
    }
    [_cpuCard addSubview:_cpuDetail];

    _memCard = [[ErhaiBentoCardView alloc] initWithFrame:NSMakeRect(kTileWidth + kTileGap, 0, kTileWidth, 88.0)];
    [_computeRow addSubview:_memCard];
    _memSymbolView = makeSymbolView(@"square.stack.3d.up", 12.0, NSFontWeightMedium, [NSColor systemGreenColor]);
    _memSymbolView.frame = NSMakeRect(11.0, 11.0, 15.0, 15.0);
    [_memCard addSubview:_memSymbolView];
    [self cardTitle:@"panel.mem.title" in:_memCard x:29.0 width:66.0];
    _memPctLabel = makeLabel([NSFont monospacedDigitSystemFontOfSize:16.5 weight:NSFontWeightBold],
                             [NSColor labelColor], NSTextAlignmentRight);
    _memPctLabel.stringValue = @"--";
    _memPctLabel.frame = NSMakeRect(96.0, 7.0, 57.0, 21.0);
    [_memCard addSubview:_memPctLabel];
    _memBarView = [[ErhaiCapsuleBarView alloc] initWithFrame:NSMakeRect(11.0, 42.5, 142.0, 7.0)];
    _memBarView.barColor = [NSColor systemGreenColor];
    [_memCard addSubview:_memBarView];
    _memUsedLabel = makeLabel([NSFont monospacedDigitSystemFontOfSize:10.5 weight:NSFontWeightRegular],
                              [NSColor secondaryLabelColor], NSTextAlignmentLeft);
    _memUsedLabel.frame = NSMakeRect(11.0, 64.0, 88.0, 15.0);
    [_memCard addSubview:_memUsedLabel];
    _memPressureDot = [[ErhaiDotView alloc] initWithFrame:NSMakeRect(102.0, 68.0, 6.5, 6.5)];
    _memPressureDot.dotColor = [NSColor systemGreenColor];
    [_memCard addSubview:_memPressureDot];
    _memPressureLabel = makeLabel([NSFont systemFontOfSize:10.5 weight:NSFontWeightRegular],
                                  [NSColor secondaryLabelColor], NSTextAlignmentRight);
    _memPressureLabel.frame = NSMakeRect(104.0, 64.0, 49.0, 15.0);
    [_memCard addSubview:_memPressureLabel];
    _memDetail = [[ErhaiDetailList alloc] initWithFrame:NSMakeRect(0, 86.0, kTileWidth, 74.0)];
    _memKvAppVal = [_memDetail addRowWithKey:LPop(@"panel.mem.kv.app") keyWidth:56.0 fontSize:10.0];
    _memKvWiredVal = [_memDetail addRowWithKey:LPop(@"panel.mem.kv.wired") keyWidth:56.0 fontSize:10.0];
    _memKvCompVal = [_memDetail addRowWithKey:LPop(@"panel.mem.kv.comp") keyWidth:56.0 fontSize:10.0];
    _memKvAvailSwapVal = [_memDetail addRowWithKey:LPop(@"panel.mem.kv.availSwap") keyWidth:60.0 fontSize:10.0];
    [_memCard addSubview:_memDetail];

    // Network
    _netCard = [[ErhaiBentoCardView alloc] initWithFrame:NSMakeRect(0, 0, kInnerWidth, 78.0)];
    [_dashboardGroup addSubview:_netCard];
    _netSymbolView = makeSymbolView(@"network", 12.0, NSFontWeightMedium, [NSColor controlAccentColor]);
    _netSymbolView.frame = NSMakeRect(12.0, 11.0, 15.0, 15.0);
    [_netCard addSubview:_netSymbolView];
    _netTitleLabel = [self cardTitle:@"panel.net.title" in:_netCard x:30.0 width:60.0];
    [_netTitleLabel sizeToFit];
    _netTitleLabel.frame = NSMakeRect(30.0, 10.0, _netTitleLabel.frame.size.width + 2.0, 16.0);
    _netKindPill = [[ErhaiPillView alloc] initWithFrame:NSMakeRect(NSMaxX(_netTitleLabel.frame) + 6.0, 10.0, 42.0, 15.0)];
    _netKindPill.font = [NSFont systemFontOfSize:9.5 weight:NSFontWeightMedium];
    _netKindPill.cornerRadius = 4.5;
    _netKindPill.horizontalPadding = 5.5;
    [_netCard addSubview:_netKindPill];
    _netSessionLabel = makeLabel([NSFont monospacedDigitSystemFontOfSize:10.0 weight:NSFontWeightRegular],
                                 [NSColor tertiaryLabelColor], NSTextAlignmentRight);
    _netSessionLabel.frame = NSMakeRect(146.0, 11.0, 178.0, 14.0);
    [_netCard addSubview:_netSessionLabel];
    NSTextField *dnArrow = makeLabel([NSFont systemFontOfSize:13.0 weight:NSFontWeightBold],
                                     [NSColor systemCyanColor], NSTextAlignmentLeft);
    dnArrow.stringValue = @"↓";
    dnArrow.frame = NSMakeRect(11.0, 41.0, 15.0, 18.0);
    [_netCard addSubview:dnArrow];
    _netDownValueLabel = makeLabel([NSFont monospacedDigitSystemFontOfSize:14.5 weight:NSFontWeightBold],
                                   [NSColor labelColor], NSTextAlignmentLeft);
    _netDownValueLabel.stringValue = @"0 KB/s";
    _netDownValueLabel.frame = NSMakeRect(26.0, 40.0, 96.0, 20.0);
    [_netCard addSubview:_netDownValueLabel];
    NSTextField *upArrow = makeLabel([NSFont systemFontOfSize:13.0 weight:NSFontWeightBold],
                                     [NSColor systemGreenColor], NSTextAlignmentLeft);
    upArrow.stringValue = @"↑";
    upArrow.frame = NSMakeRect(123.0, 41.0, 15.0, 18.0);
    [_netCard addSubview:upArrow];
    _netUpValueLabel = makeLabel([NSFont monospacedDigitSystemFontOfSize:14.5 weight:NSFontWeightBold],
                                 [NSColor labelColor], NSTextAlignmentLeft);
    _netUpValueLabel.stringValue = @"0 KB/s";
    _netUpValueLabel.frame = NSMakeRect(138.0, 40.0, 92.0, 20.0);
    [_netCard addSubview:_netUpValueLabel];
    _netSparkView = [[ErhaiSparklineView alloc] initWithFrame:NSMakeRect(234.0, 36.0, 90.0, 28.0)];
    _netSparkView.primaryColor = [NSColor systemCyanColor];
    _netSparkView.secondaryColor = [NSColor systemGreenColor];
    [_netCard addSubview:_netSparkView];
    _netDetail = [[ErhaiDetailList alloc] initWithFrame:NSMakeRect(0, 78.0, kInnerWidth, 42.0)];
    _netKvIfaceVal = [_netDetail addRowWithKey:LPop(@"panel.net.kv.iface") keyWidth:68.0 fontSize:10.5];
    _netKvPacketsVal = [_netDetail addRowWithKey:LPop(@"panel.net.kv.packets") keyWidth:68.0 fontSize:10.5];
    [_netCard addSubview:_netDetail];

    // Power and thermal
    _powerCard = [[ErhaiBentoCardView alloc] initWithFrame:NSMakeRect(0, 0, kInnerWidth, 80.0)];
    [_dashboardGroup addSubview:_powerCard];
    _powerSymbolView = makeSymbolView(@"battery.100percent", 13.0, NSFontWeightMedium, [NSColor systemGreenColor]);
    _powerSymbolView.frame = NSMakeRect(12.0, 10.0, 18.0, 18.0);
    [_powerCard addSubview:_powerSymbolView];
    _powerStateLabel = makeLabel([NSFont monospacedDigitSystemFontOfSize:13.0 weight:NSFontWeightSemibold],
                                 [NSColor labelColor], NSTextAlignmentLeft);
    _powerStateLabel.frame = NSMakeRect(34.0, 10.0, 146.0, 18.0);
    [_powerCard addSubview:_powerStateLabel];
    _powerBadgePill = [[ErhaiPillView alloc] initWithFrame:NSMakeRect(184.0, 10.0, 140.0, 18.0)];
    _powerBadgePill.font = [NSFont monospacedDigitSystemFontOfSize:10.0 weight:NSFontWeightSemibold];
    _powerBadgePill.cornerRadius = 6.0;
    _powerBadgePill.horizontalPadding = 6.5;
    [_powerCard addSubview:_powerBadgePill];
    _powerBarView = [[ErhaiCapsuleBarView alloc] initWithFrame:NSMakeRect(12.0, 38.0, kInnerWidth - 24.0, 6.0)];
    _powerBarView.barColor = [NSColor systemGreenColor];
    [_powerCard addSubview:_powerBarView];
    _powerTimeLabel = makeLabel([NSFont monospacedDigitSystemFontOfSize:11.0 weight:NSFontWeightRegular],
                                [NSColor secondaryLabelColor], NSTextAlignmentLeft);
    [_powerCard addSubview:_powerTimeLabel];
    _thermalDot = [[ErhaiDotView alloc] initWithFrame:NSZeroRect];
    _thermalDot.dotColor = [NSColor systemGreenColor];
    [_powerCard addSubview:_thermalDot];
    _thermalLabel = makeLabel([NSFont monospacedDigitSystemFontOfSize:11.0 weight:NSFontWeightRegular],
                              [NSColor secondaryLabelColor], NSTextAlignmentRight);
    [_powerCard addSubview:_thermalLabel];
    _powerDetail = [[ErhaiDetailList alloc] initWithFrame:NSMakeRect(0, 78.0, kInnerWidth, 58.0)];
    _powerKvInVal = [_powerDetail addRowWithKey:LPop(@"panel.power.kv.input") keyWidth:74.0 fontSize:10.5];
    _powerKvBattSysVal = [_powerDetail addRowWithKey:LPop(@"panel.power.kv.battSys") keyWidth:74.0 fontSize:10.5];
    _powerKvThermVal = [_powerDetail addRowWithKey:LPop(@"panel.power.kv.thermal") keyWidth:74.0 fontSize:10.5];
    [_powerCard addSubview:_powerDetail];

    // Hardware and system, shown expanded
    _hwCard = [[ErhaiBentoCardView alloc] initWithFrame:NSMakeRect(0, 0, kInnerWidth, 94.0)];
    [_dashboardGroup addSubview:_hwCard];
    NSImageView *hwSym = makeSymbolView(@"cpu.fill", 12.0, NSFontWeightMedium, [NSColor controlAccentColor]);
    hwSym.frame = NSMakeRect(12.0, 10.0, 15.0, 15.0);
    [_hwCard addSubview:hwSym];
    [self cardTitle:@"panel.hw.title" in:_hwCard x:30.0 width:200.0];
    _hwDetail = [[ErhaiDetailList alloc] initWithFrame:NSMakeRect(0, 31.0, kInnerWidth, 72.0)];
    _hwKvGpuVal = [_hwDetail addRowWithKey:LPop(@"panel.hw.kv.gpu") keyWidth:72.0 fontSize:10.5];
    _hwKvDisplayVal = [_hwDetail addRowWithKey:LPop(@"panel.hw.kv.display") keyWidth:72.0 fontSize:10.5];
    _hwKvStorageVal = [_hwDetail addRowWithKey:LPop(@"panel.hw.kv.storage") keyWidth:72.0 fontSize:10.5];
    _hwKvSysVal = [_hwDetail addRowWithKey:LPop(@"panel.hw.kv.sys") keyWidth:72.0 fontSize:10.5];
    [_hwCard addSubview:_hwDetail];

    _expandToggleBtn = [[ErhaiPillView alloc] initWithFrame:NSMakeRect(0, 0, kInnerWidth, 28.0)];
    _expandToggleBtn.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
    _expandToggleBtn.pillStyle = ErhaiPillStyleCard;
    _expandToggleBtn.cornerRadius = 9.0;
    _expandToggleBtn.onAction = ^{
        ErhaiStatusPopoverController *s = weakSelf;
        s.expandAllDetails = !s.expandAllDetails;
    };
    [_dashboardGroup addSubview:_expandToggleBtn];

    // Boot switch
    _switchCard = [[ErhaiBentoCardView alloc] initWithFrame:NSMakeRect(0, 0, kInnerWidth, 48.0)];
    [_dashboardGroup addSubview:_switchCard];
    _pendingBanner = [[ErhaiFlippedView alloc] initWithFrame:NSMakeRect(12.0, 8.0, kInnerWidth - 24.0, 24.0)];
    _pendingLabel = makeLabel([NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium],
                              [NSColor controlAccentColor], NSTextAlignmentLeft);
    _pendingLabel.frame = NSMakeRect(2.0, 4.0, 236.0, 16.0);
    [_pendingBanner addSubview:_pendingLabel];
    _pendingCancelPill = [[ErhaiPillView alloc] initWithFrame:NSMakeRect(254.0, 2.0, 58.0, 20.0)];
    _pendingCancelPill.text = LPop(@"panel.switch.cancel");
    _pendingCancelPill.font = [NSFont systemFontOfSize:10.5 weight:NSFontWeightMedium];
    _pendingCancelPill.pillStyle = ErhaiPillStyleAccentSubtle;
    _pendingCancelPill.cornerRadius = 6.0;
    _pendingCancelPill.onAction = ^{
        [weakSelf.delegate popoverRequestCancelPendingBoot];
    };
    [_pendingBanner addSubview:_pendingCancelPill];
    [_switchCard addSubview:_pendingBanner];
}

- (NSButton *)checkbox:(NSString *)title in:(NSView *)card {
    NSButton *btn = [NSButton checkboxWithTitle:title target:self action:@selector(onCustomizeControlChanged:)];
    btn.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular];
    [card addSubview:btn];
    return btn;
}

- (ErhaiBentoCardView *)customizeCard:(NSString *)titleKey {
    ErhaiBentoCardView *card = [[ErhaiBentoCardView alloc] initWithFrame:NSMakeRect(0, 0, kInnerWidth, 40.0)];
    NSTextField *title = makeLabel([NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold],
                                   [NSColor secondaryLabelColor], NSTextAlignmentLeft);
    title.stringValue = LPop(titleKey);
    title.frame = NSMakeRect(12.0, 9.0, kInnerWidth - 24.0, 16.0);
    [card addSubview:title];
    [_customizeGroup addSubview:card];
    return card;
}

- (NSSegmentedControl *)segmented:(NSArray<NSString *> *)keys in:(NSView *)card {
    NSMutableArray *labels = [NSMutableArray array];
    for (NSString *key in keys) [labels addObject:LPop(key)];
    NSSegmentedControl *seg = [NSSegmentedControl segmentedControlWithLabels:labels
                                                                 trackingMode:NSSegmentSwitchTrackingSelectOne
                                                                       target:self
                                                                       action:@selector(onCustomizeControlChanged:)];
    seg.controlSize = NSControlSizeSmall;
    seg.font = [NSFont systemFontOfSize:11.0 weight:NSFontWeightRegular];
    [card addSubview:seg];
    return seg;
}

- (void)buildCustomizeViews {
    _customizeGroup = [[ErhaiFlippedView alloc] initWithFrame:NSMakeRect(kPadX, 60.0, kInnerWidth, 354.0)];
    _customizeGroup.hidden = YES;
    [_container addSubview:_customizeGroup];

    _custBarCard = [self customizeCard:@"cust.bar.section"];
    _chkBarCpu = [self checkbox:LPop(@"cust.bar.cpu") in:_custBarCard];
    _chkBarMem = [self checkbox:LPop(@"cust.bar.memory") in:_custBarCard];
    _chkBarNetwork = [self checkbox:LPop(@"cust.bar.network") in:_custBarCard];
    _chkBarPower = [self checkbox:LPop(@"cust.bar.power") in:_custBarCard];
    _chkBarPowerBatt = [self checkbox:LPop(@"cust.bar.powerBattery") in:_custBarCard];
    ErhaiHairlineView *barSep = [[ErhaiHairlineView alloc] initWithFrame:NSMakeRect(12.0, 98.0, kInnerWidth - 24.0, 1.0)];
    [_custBarCard addSubview:barSep];
    NSTextField *styleLbl = makeLabel([NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular],
                                      [NSColor secondaryLabelColor], NSTextAlignmentLeft);
    styleLbl.stringValue = LPop(@"cust.bar.netStyle");
    styleLbl.frame = NSMakeRect(12.0, 107.0, 88.0, 17.0);
    [_custBarCard addSubview:styleLbl];
    _segNetStyle = [self segmented:@[@"cust.bar.netSingle", @"cust.bar.netDual"] in:_custBarCard];
    _segNetStyle.frame = NSMakeRect(106.0, 104.0, 218.0, 22.0);
    [_segNetStyle setWidth:106.0 forSegment:0];
    [_segNetStyle setWidth:106.0 forSegment:1];
    [self gridOf:@[_chkBarCpu, _chkBarMem, _chkBarNetwork, _chkBarPower] y:30.0];
    _chkBarPowerBatt.frame = NSMakeRect(12.0, 74.0, kInnerWidth - 24.0, 18.0);
    _custBarCard.frame = NSMakeRect(0, 0, kInnerWidth, 134.0);

    _custPanelCard = [self customizeCard:@"cust.panel.section"];
    _chkPanelCompute = [self checkbox:LPop(@"cust.panel.compute") in:_custPanelCard];
    _chkPanelNetwork = [self checkbox:LPop(@"cust.panel.network") in:_custPanelCard];
    _chkPanelPower = [self checkbox:LPop(@"cust.panel.power") in:_custPanelCard];
    _chkPanelExpandDefault = [self checkbox:LPop(@"cust.panel.expandDefault") in:_custPanelCard];
    NSMutableArray *panelChecks = [@[_chkPanelCompute, _chkPanelNetwork, _chkPanelPower] mutableCopy];
    if (_model.hasBootSwitch) {
        _chkPanelSwitch = [self checkbox:LPop(@"cust.panel.switch") in:_custPanelCard];
        [panelChecks addObject:_chkPanelSwitch];
    }
    [panelChecks addObject:_chkPanelExpandDefault];
    CGFloat panelH = [self gridOf:panelChecks y:30.0];
    _custPanelCard.frame = NSMakeRect(0, 0, kInnerWidth, 30.0 + panelH + 8.0);

    _custControlsCard = [self customizeCard:@"cust.controls.section"];
    NSTextField *panelHead = makeLabel([NSFont systemFontOfSize:10.0 weight:NSFontWeightRegular],
                                       [NSColor tertiaryLabelColor], NSTextAlignmentLeft);
    panelHead.stringValue = LPop(@"cust.controls.panel");
    panelHead.frame = NSMakeRect(kInnerWidth - 152.0, 10.0, 70.0, 14.0);
    [_custControlsCard addSubview:panelHead];
    NSTextField *barHead = makeLabel([NSFont systemFontOfSize:10.0 weight:NSFontWeightRegular],
                                     [NSColor tertiaryLabelColor], NSTextAlignmentLeft);
    barHead.stringValue = LPop(@"cust.controls.bar");
    barHead.frame = NSMakeRect(kInnerWidth - 76.0, 10.0, 70.0, 14.0);
    [_custControlsCard addSubview:barHead];
    _chkControlPanel = [NSMutableArray array];
    _chkControlBar = [NSMutableArray array];
    CGFloat cy = 30.0;
    for (ErhaiControl *control in _model.controls) {
        NSTextField *name = makeLabel([NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular], [NSColor labelColor],
                                      NSTextAlignmentLeft);
        name.stringValue = control.label;
        name.frame = NSMakeRect(12.0, cy, kInnerWidth - 176.0, 18.0);
        [_custControlsCard addSubview:name];
        NSButton *inPanel = [self checkbox:@"" in:_custControlsCard];
        inPanel.identifier = control.identifier;
        inPanel.frame = NSMakeRect(kInnerWidth - 148.0, cy, 22.0, 18.0);
        [_chkControlPanel addObject:inPanel];
        NSButton *inBar = [self checkbox:@"" in:_custControlsCard];
        inBar.identifier = control.identifier;
        inBar.frame = NSMakeRect(kInnerWidth - 72.0, cy, 22.0, 18.0);
        [_chkControlBar addObject:inBar];
        cy += 22.0;
    }
    _custControlsCard.frame = NSMakeRect(0, 0, kInnerWidth, cy + 6.0);

    _custGeneralCard = [self customizeCard:@"cust.refresh.section"];
    _segRefresh = [self segmented:@[@"cust.refresh.1s", @"cust.refresh.2s", @"cust.refresh.5s", @"cust.refresh.10s"]
                               in:_custGeneralCard];
    _segRefresh.frame = NSMakeRect(12.0, 31.0, kInnerWidth - 24.0, 24.0);
    for (NSInteger s = 0; s < 4; ++s) [_segRefresh setWidth:75.0 forSegment:s];
    CGFloat gh = 64.0;
    if (_model.showsLaunchAtLogin) {
        _chkLaunchAtLogin = [self checkbox:LPop(@"cust.launchAtLogin") in:_custGeneralCard];
        _chkLaunchAtLogin.frame = NSMakeRect(12.0, 62.0, kInnerWidth - 24.0, 18.0);
        gh = 88.0;
    }
    _custGeneralCard.frame = NSMakeRect(0, 0, kInnerWidth, gh);

    _profileLabel = makeLabel([NSFont systemFontOfSize:10.0 weight:NSFontWeightRegular],
                              [NSColor secondaryLabelColor], NSTextAlignmentCenter);
    _profileLabel.stringValue = _model.profileLabel;
    _profileLabel.toolTip = _model.profileLabel;
    [_customizeGroup addSubview:_profileLabel];

    __weak typeof(self) weakSelf = self;
    _resetBtn = [[ErhaiPillView alloc] initWithFrame:NSMakeRect(0, 0, 102.0, 28.0)];
    _resetBtn.text = LPop(@"cust.reset");
    _resetBtn.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
    _resetBtn.pillStyle = ErhaiPillStyleCard;
    _resetBtn.cornerRadius = 8.0;
    _resetBtn.onAction = ^{
        [weakSelf.delegate popoverDidResetDefaultPrefs];
    };
    [_customizeGroup addSubview:_resetBtn];
    _doneBtn = [[ErhaiPillView alloc] initWithFrame:NSMakeRect(kInnerWidth - 94.0, 0, 94.0, 28.0)];
    _doneBtn.text = LPop(@"cust.done");
    _doneBtn.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold];
    _doneBtn.pillStyle = ErhaiPillStyleAccentSolid;
    _doneBtn.cornerRadius = 8.0;
    _doneBtn.onAction = ^{
        weakSelf.customizeMode = NO;
    };
    [_customizeGroup addSubview:_doneBtn];
}

// Two columns of checkboxes from y; returns the height used.
- (CGFloat)gridOf:(NSArray<NSButton *> *)boxes y:(CGFloat)y {
    for (NSUInteger i = 0; i < boxes.count; ++i) {
        CGFloat x = (i % 2) ? 172.0 : 12.0;
        boxes[i].frame = NSMakeRect(x, y + 22.0 * (CGFloat)(i / 2), (i % 2) ? 152.0 : 154.0, 18.0);
    }
    return 22.0 * (CGFloat)((boxes.count + 1) / 2) - 4.0;
}

#pragma mark - Layout & Mode Switching

- (void)setCustomizeMode:(BOOL)customizeMode {
    if (_customizeMode == customizeMode) return;
    _customizeMode = customizeMode;
    _customizeBtn.activeHighlight = customizeMode;
    [self syncCustomizeControlsFromPrefs];
    [self relayoutPopover];
}

- (void)setExpandAllDetails:(BOOL)expandAllDetails {
    if (_expandAllDetails == expandAllDetails) return;
    _expandAllDetails = expandAllDetails;
    if (self.isViewLoaded) {
        _expandHeaderBtn.activeHighlight = expandAllDetails;
        [self relayoutPopover];
    }
}

- (void)setLaunchAtLogin:(BOOL)launchAtLogin {
    _launchAtLogin = launchAtLogin;
    _chkLaunchAtLogin.state = launchAtLogin ? NSControlStateValueOn : NSControlStateValueOff;
}

- (void)setPrefs:(ErhaiStatusPrefs)prefs {
    _prefs = prefs;
    _expandAllDetails = prefs.expandAllDetails;
    if (!self.isViewLoaded) return;
    _expandHeaderBtn.activeHighlight = _expandAllDetails;
    [self syncCustomizeControlsFromPrefs];
    [self relayoutPopover];
}

static NSControlStateValue onOff(BOOL on) {
    return on ? NSControlStateValueOn : NSControlStateValueOff;
}

- (void)syncCustomizeControlsFromPrefs {
    if (!_chkBarCpu) return;
    _chkBarCpu.state = onOff(_prefs.showCpu);
    _chkBarMem.state = onOff(_prefs.showMemory);
    _chkBarNetwork.state = onOff(_prefs.showBarNetwork);
    _chkBarPower.state = onOff(_prefs.showPower);
    _chkBarPowerBatt.state = onOff(_prefs.showPowerOnBattery);
    _chkBarPowerBatt.enabled = _prefs.showPower;
    _segNetStyle.selectedSegment = _prefs.barNetDualStacked ? 1 : 0;

    _chkPanelCompute.state = onOff(_prefs.showPanelCompute);
    _chkPanelNetwork.state = onOff(_prefs.showPanelNetwork);
    _chkPanelPower.state = onOff(_prefs.showPanelPower);
    _chkPanelSwitch.state = onOff(_prefs.showPanelBootSwitch);
    _chkPanelExpandDefault.state = onOff(_prefs.expandAllDetails);

    NSUserDefaults *d = [NSUserDefaults standardUserDefaults];
    for (NSButton *b in _chkControlPanel) b.state = onOff([d boolForKey:ErhaiPrefControlInPanel(b.identifier)]);
    for (NSButton *b in _chkControlBar) b.state = onOff([d boolForKey:ErhaiPrefControlInBar(b.identifier)]);

    _chkLaunchAtLogin.state = onOff(_launchAtLogin);
    double iv = erhai_clamp_refresh_interval(_prefs.refreshIntervalSec);
    _segRefresh.selectedSegment = iv <= 1.2 ? 0 : iv <= 3.0 ? 1 : iv <= 7.0 ? 2 : 3;
}

- (void)onCustomizeControlChanged:(id)sender {
    if (sender == _chkLaunchAtLogin) {
        [self.delegate popoverRequestLaunchAtLogin:_chkLaunchAtLogin.state == NSControlStateValueOn];
        return;
    }
    if ([_chkControlPanel containsObject:sender] || [_chkControlBar containsObject:sender]) {
        NSButton *b = sender;
        NSString *key = [_chkControlPanel containsObject:b] ? ErhaiPrefControlInPanel(b.identifier)
                                                            : ErhaiPrefControlInBar(b.identifier);
        [[NSUserDefaults standardUserDefaults] setBool:b.state == NSControlStateValueOn forKey:key];
        [self.delegate popoverDidChangeControlPlacement];
        return;
    }
    _prefs.showCpu = (_chkBarCpu.state == NSControlStateValueOn);
    _prefs.showMemory = (_chkBarMem.state == NSControlStateValueOn);
    _prefs.showBarNetwork = (_chkBarNetwork.state == NSControlStateValueOn);
    _prefs.showPower = (_chkBarPower.state == NSControlStateValueOn);
    _prefs.showPowerOnBattery = (_chkBarPowerBatt.state == NSControlStateValueOn);
    _chkBarPowerBatt.enabled = _prefs.showPower;
    _prefs.barNetDualStacked = (_segNetStyle.selectedSegment == 1);

    _prefs.showPanelCompute = (_chkPanelCompute.state == NSControlStateValueOn);
    _prefs.showPanelNetwork = (_chkPanelNetwork.state == NSControlStateValueOn);
    _prefs.showPanelPower = (_chkPanelPower.state == NSControlStateValueOn);
    if (_chkPanelSwitch) _prefs.showPanelBootSwitch = (_chkPanelSwitch.state == NSControlStateValueOn);
    BOOL newExpand = (_chkPanelExpandDefault.state == NSControlStateValueOn);
    if (_prefs.expandAllDetails != newExpand) {
        _prefs.expandAllDetails = newExpand;
        _expandAllDetails = newExpand;
        _expandHeaderBtn.activeHighlight = newExpand;
    }

    static const double kRefreshChoices[4] = { 1.0, 2.0, 5.0, 10.0 };
    NSInteger rIdx = _segRefresh.selectedSegment;
    if (rIdx < 0 || rIdx >= 4) rIdx = 1;
    _prefs.refreshIntervalSec = kRefreshChoices[rIdx];

    [self relayoutPopover];
    [self.delegate popoverDidUpdatePrefs:_prefs];
}

- (void)refreshHeader {
    [_titleLabel sizeToFit];
    _titleLabel.frame = NSMakeRect(44.0, 1.0, MIN(_titleLabel.frame.size.width, kInnerWidth - 140.0), 18.0);
    [_macOSField sizeToFit];
    _macOSField.frame = NSMakeRect(44.0, 20.0, _macOSField.frame.size.width, 16.0);
    if (!_platformPill) return;
    if (_platformState == ErhaiUpdateStateAvailable && _platformLatest.length > 0) {
        _platformPill.text = [NSString stringWithFormat:@"↑ %@", _platformLatest];
        _platformPill.pillStyle = ErhaiPillStyleAccentSolid;
    } else {
        _platformPill.text = [NSString stringWithFormat:LPop(@"header.platformVersion"), _model.platformVersion];
        _platformPill.pillStyle = ErhaiPillStyleNeutral;
    }
    CGFloat x = NSMaxX(_macOSField.frame) + 4.0;
    _platformPill.frame = NSMakeRect(x, 20.0, MIN([_platformPill fittedWidth], kInnerWidth - 94.0 - x), 16.0);
}

- (void)refreshFooter {
    if (_toolState == ErhaiUpdateStateAvailable && _toolLatest.length > 0) {
        _toolPill.text = [NSString stringWithFormat:@"ErhaiStatus ↑ v%@", _toolLatest];
        _toolPill.pillStyle = ErhaiPillStyleAccentSolid;
    } else {
        _toolPill.text = [NSString stringWithFormat:@"ErhaiStatus %@", _model.toolVersionLabel];
        _toolPill.pillStyle = ErhaiPillStyleNeutral;
    }
    CGFloat aW = [_authorPill fittedWidth];
    _authorPill.frame = NSMakeRect(kInnerWidth - aW, 1.0, aW, 16.0);
    _toolPill.frame = NSMakeRect(0, 1.0, MIN([_toolPill fittedWidth], kInnerWidth - aW - 8.0), 16.0);
}

// Places a section below the previous one; a hidden section takes no space.
- (void)stack:(NSView *)view height:(CGFloat)height y:(CGFloat *)y count:(unsigned *)count {
    view.hidden = height <= 0.0;
    if (view.hidden) return;
    if ((*count)++) *y += 8.0;
    view.frame = NSMakeRect(0, *y, kInnerWidth, height);
    *y += height;
}

- (BOOL)controlVisible:(ErhaiControl *)control {
    return [[NSUserDefaults standardUserDefaults] boolForKey:ErhaiPrefControlInPanel(control.identifier)];
}

- (CGFloat)layoutControls {
    NSMutableArray *visible = [NSMutableArray array];
    for (ErhaiControlTile *tile in _tiles) {
        tile.hidden = ![self controlVisible:tile.control];
        if (!tile.hidden) [visible addObject:tile];
    }
    return flowLayout(visible, kInnerWidth, 40.0, kTileGap, 0.0, NO, ^CGFloat(NSView *v) {
        (void)v;
        return 0.0;
    });
}

- (CGFloat)layoutCompute {
    if (!_prefs.showPanelCompute) return 0.0;
    CGFloat h = 88.0;
    _cpuDetail.hidden = _memDetail.hidden = !_expandAllDetails;
    if (_expandAllDetails) {
        for (unsigned i = 0; i < kErhaiMaxClusters; ++i) [_cpuDetail setRow:_cpuKvCluster[i] hidden:i >= _clusterRows];
        CGFloat ch = [_cpuDetail layoutWithWidth:kTileWidth inset:11.0];
        CGFloat mh = [_memDetail layoutWithWidth:kTileWidth inset:11.0];
        _cpuDetail.frame = NSMakeRect(0, 86.0, kTileWidth, ch);
        _memDetail.frame = NSMakeRect(0, 86.0, kTileWidth, mh);
        h += MAX(ch, mh);
    }
    _cpuCard.frame = NSMakeRect(0, 0, kTileWidth, h);
    _memCard.frame = NSMakeRect(kTileWidth + kTileGap, 0, kTileWidth, h);
    return h;
}

- (CGFloat)layoutDetail:(ErhaiDetailList *)detail top:(CGFloat)top {
    detail.hidden = !_expandAllDetails;
    if (detail.hidden) return top;
    CGFloat h = [detail layoutWithWidth:kInnerWidth inset:12.0];
    detail.frame = NSMakeRect(0, top, kInnerWidth, h);
    return top + h;
}

- (CGFloat)layoutPower {
    if (!_prefs.showPanelPower) return 0.0;
    _powerBarView.hidden = !_batteryInstalled;
    _powerTimeLabel.hidden = !_batteryInstalled;
    _powerRowY = _batteryInstalled ? 53.0 : 36.0;
    [self placePowerRow];
    [_powerDetail setRow:_powerKvBattSysVal hidden:!_batteryInstalled];
    return [self layoutDetail:_powerDetail top:_powerRowY + 25.0];
}

// The thermal state sits at the right of the power card's bottom row, sized to its text; the time takes the rest.
- (void)placePowerRow {
    CGFloat rowY = _powerRowY;
    CGFloat thW = MIN(184.0, ceil([_thermalLabel sizeThatFits:NSMakeSize(CGFLOAT_MAX, 20.0)].width) + 2.0);
    _thermalLabel.frame = NSMakeRect(kInnerWidth - 12.0 - thW, rowY, thW, 16.0);
    _thermalDot.frame = NSMakeRect(NSMinX(_thermalLabel.frame) - 9.0, rowY + 4.5, 6.5, 6.5);
    _powerTimeLabel.frame = NSMakeRect(12.0, rowY, MAX(104.0, NSMinX(_thermalDot.frame) - 16.0), 16.0);
}

- (CGFloat)layoutBootSwitch {
    if (!_model.hasBootSwitch || !_prefs.showPanelBootSwitch) return 0.0;
    BOOL pending = _pendingText.length > 0;
    NSMutableArray<NSView *> *buttons = [NSMutableArray array];
    for (ErhaiBootTarget *target in _bootTargets) [buttons addObject:_bootButtons[target.identifier]];
    if (!pending && buttons.count == 0) return 0.0;
    _pendingBanner.hidden = !pending;
    CGFloat top = pending ? 41.0 : 9.0;
    CGFloat h = flowLayout(buttons, kInnerWidth - 24.0, 30.0, 8.0, top, YES, ^CGFloat(NSView *v) {
        return [(ErhaiPillView *)v fittedWidth];
    });
    for (NSView *b in buttons) b.frame = NSOffsetRect(b.frame, 12.0, 0.0);
    return (buttons.count ? top + h : top - 8.0) + 9.0;
}

- (void)relayoutPopover {
    if (!_container) return;
    const CGFloat contentTop = 60.0;
    CGFloat bodyH = 0.0;

    if (_customizeMode) {
        _dashboardGroup.hidden = YES;
        _customizeGroup.hidden = NO;
        CGFloat y = 0.0;
        unsigned n = 0;
        [self stack:_custBarCard height:_custBarCard.frame.size.height y:&y count:&n];
        [self stack:_custPanelCard height:_custPanelCard.frame.size.height y:&y count:&n];
        [self stack:_custControlsCard height:_model.controls.count ? _custControlsCard.frame.size.height : 0.0
                  y:&y count:&n];
        [self stack:_custGeneralCard height:_custGeneralCard.frame.size.height y:&y count:&n];
        _profileLabel.frame = NSMakeRect(0, y + 6.0, kInnerWidth, 14.0);
        y += 26.0;
        _resetBtn.frame = NSMakeRect(0, y, 102.0, 28.0);
        _doneBtn.frame = NSMakeRect(kInnerWidth - 94.0, y, 94.0, 28.0);
        bodyH = y + 28.0;
        _customizeGroup.frame = NSMakeRect(kPadX, contentTop, kInnerWidth, bodyH);
    } else {
        _customizeGroup.hidden = YES;
        _dashboardGroup.hidden = NO;
        CGFloat y = 0.0;
        unsigned n = 0;
        [self stack:_controlsGroup height:[self layoutControls] y:&y count:&n];
        unsigned beforeModules = n;
        [self stack:_computeRow height:[self layoutCompute] y:&y count:&n];
        CGFloat netH = _prefs.showPanelNetwork ? [self layoutDetail:_netDetail top:78.0] : 0.0;
        [self stack:_netCard height:netH y:&y count:&n];
        [self stack:_powerCard height:[self layoutPower] y:&y count:&n];
        [_hwDetail setRow:_hwKvGpuVal hidden:!(_model.gpuName || (_available & ErhaiAvailableGpuFreq))];
        [self stack:_hwCard height:_expandAllDetails ? [self layoutDetail:_hwDetail top:31.0] + 4.0 : 0.0 y:&y count:&n];
        BOOL anyModule = n > beforeModules;
        [self stack:_emptyHintCard height:anyModule ? 0.0 : 58.0 y:&y count:&n];
        _expandToggleBtn.text = LPop(_expandAllDetails ? @"panel.expand.less" : @"panel.expand.more");
        _expandToggleBtn.symbolName = _expandAllDetails ? @"chevron.up" : @"chevron.down";
        [self stack:_expandToggleBtn height:28.0 y:&y count:&n];
        [self stack:_switchCard height:[self layoutBootSwitch] y:&y count:&n];
        bodyH = y;
        _dashboardGroup.frame = NSMakeRect(kPadX, contentTop, kInnerWidth, bodyH);
    }

    _footerRow.frame = NSMakeRect(kPadX, contentTop + bodyH + 10.0, kInnerWidth, 18.0);
    CGFloat totalH = contentTop + bodyH + 10.0 + 18.0 + 10.0;
    NSSize targetSize = NSMakeSize(kPopoverWidth, totalH);
    // Let NSPopover resize both its window and content view; mutating _effectView size first
    // leaves NSPopover believing the size already matches, so expanding clips the top.
    self.preferredContentSize = targetSize;
    if (self.owningPopover) {
        self.owningPopover.contentSize = targetSize;
    } else {
        [_effectView setFrameSize:targetSize];
    }
}

- (ErhaiDetail)detailsNeeded {
    if (_customizeMode) return 0;
    ErhaiDetail d = 0;
    if (_prefs.showPanelCompute) {
        d |= ErhaiDetailMemory;
        if (_model.hasClusterFreq || _expandAllDetails) d |= ErhaiDetailClusters;
        if (_model.hasCpuTemp) d |= ErhaiDetailCpuTemp;
        if (_expandAllDetails) d |= ErhaiDetailLoad;
    }
    if (_expandAllDetails) {
        d |= ErhaiDetailHardware;
        if (_prefs.showPanelNetwork) d |= ErhaiDetailAddresses;
        if (_prefs.showPanelPower) {
            if (_model.hasCpuTemp) d |= ErhaiDetailCpuTemp;
            if (_model.hasSpeedLimit) d |= ErhaiDetailSpeedLimit;
        }
    }
    return d;
}

#pragma mark - Live Updates

- (void)updateControls {
    for (ErhaiControlTile *tile in _tiles) [tile refresh];
}

- (void)updateToolRelease:(ErhaiUpdateState)state latestVersion:(NSString *)latestVersion {
    _toolState = state;
    _toolLatest = [latestVersion copy];
    if (self.isViewLoaded) [self refreshFooter];
}

- (void)updatePlatformRelease:(ErhaiUpdateState)state latestVersion:(NSString *)latestVersion {
    _platformState = state;
    _platformLatest = [latestVersion copy];
    if (self.isViewLoaded) [self refreshHeader];
}

- (void)updateBootTargets:(NSArray<ErhaiBootTarget *> *)targets pendingLabel:(NSString *)pendingLabel {
    BOOL changed = ![_bootTargets isEqualToArray:targets] || !((_pendingText == pendingLabel) ||
                                                                [_pendingText isEqualToString:pendingLabel]);
    _bootTargets = [targets copy];
    _pendingText = [pendingLabel copy];
    if (!self.isViewLoaded) return;
    __weak typeof(self) weakSelf = self;
    for (ErhaiBootTarget *target in targets) {
        if (_bootButtons[target.identifier]) continue;
        ErhaiPillView *b = [[ErhaiPillView alloc] initWithFrame:NSMakeRect(0, 0, 152.0, 30.0)];
        b.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
        b.cornerRadius = 8.0;
        b.symbolName = @"arrow.clockwise.circle";
        b.text = [NSString stringWithFormat:LPop(@"panel.switch.restartTo"), target.label];
        b.onAction = ^{
            [weakSelf.delegate popoverRequestBoot:target];
        };
        _bootButtons[target.identifier] = b;
        [_switchCard addSubview:b];
    }
    for (NSString *identifier in _bootButtons) {
        BOOL present = NO;
        for (ErhaiBootTarget *target in targets) present |= [target.identifier isEqualToString:identifier];
        _bootButtons[identifier].hidden = !present;
    }
    if (pendingLabel) {
        setText(_pendingLabel, [NSString stringWithFormat:LPop(@"panel.switch.pending"), pendingLabel]);
        CGFloat cancelW = MAX(52.0, [_pendingCancelPill fittedWidth]);
        _pendingCancelPill.frame = NSMakeRect((kInnerWidth - 24.0) - cancelW, 2.0, cancelW, 20.0);
    }
    if (changed) [self relayoutPopover];
}

- (void)updateWithCpu:(ErhaiCpuSample)cpu
         cpuSparkline:(const double *)cpuHistory
             cpuCount:(unsigned)cpuCount
               memory:(ErhaiMemSample)mem
              details:(ErhaiMenuDetails)details
              network:(ErhaiNetSample)net
          rxSparkline:(const double *)rxHistory
          txSparkline:(const double *)txHistory
             netCount:(unsigned)netCount
                power:(ErhaiPowerSample)power
         thermalState:(NSProcessInfoThermalState)thermalState {
    if (!self.isViewLoaded) return;
    // What decides the cards' shape comes first, so the values below land in the new layout.
    BOOL battery = power.valid ? power.batteryInstalled : _batteryInstalled;
    unsigned clusterRows = _expandAllDetails && _prefs.showPanelCompute ? details.clusterCount : _clusterRows;
    if (details.available != _available || battery != _batteryInstalled || clusterRows != _clusterRows) {
        _available = details.available;
        _batteryInstalled = battery;
        _clusterRows = clusterRows;
        [self relayoutPopover];
    }
    if (_prefs.showPanelCompute) [self refreshComputeWithCpu:cpu history:cpuHistory count:cpuCount memory:mem details:details];
    if (_prefs.showPanelNetwork) [self refreshNetwork:net details:details rx:rxHistory tx:txHistory count:netCount];
    if (_prefs.showPanelPower) [self refreshPower:power details:details thermalState:thermalState];
    if (_expandAllDetails) [self refreshHardware:details];
}

- (NSString *)clusterName:(unsigned)index {
    NSArray *names = _model.clusterNames;
    NSString *name = index < names.count && [names[index] length] ? names[index] : nil;
    return name ?: [NSString stringWithFormat:LPop(@"panel.cpu.cluster"), index + 1];
}

- (void)refreshComputeWithCpu:(ErhaiCpuSample)cpu
                      history:(const double *)cpuHistory
                        count:(unsigned)cpuCount
                       memory:(ErhaiMemSample)mem
                      details:(ErhaiMenuDetails)details {
    setText(_cpuPctLabel, cpu.valid ? [NSString stringWithFormat:@"%d%%",
                                       (int)llround(erhai_clamp_percent(cpu.totalPercent))] : @"--");
    [_cpuSparkView setPrimarySamples:cpuHistory count:cpuCount maxScale:100.0];

    NSString *split = cpu.valid ? [NSString stringWithFormat:LPop(@"panel.cpu.userSys"),
                                   (int)llround(cpu.userPercent), (int)llround(cpu.systemPercent)] : @"--";
    NSMutableArray<NSString *> *ghz = [NSMutableArray arrayWithCapacity:kErhaiMaxClusters];
    for (unsigned i = 0; i < details.clusterCount; ++i) {
        if (details.clusters[i].freqValid) [ghz addObject:[NSString stringWithFormat:@"%.2f", details.clusters[i].mhz / 1000.0]];
    }
    NSMutableArray<NSString *> *footer = [NSMutableArray array];
    BOOL haveFreq = _available & ErhaiAvailableClusterFreq;
    if (ghz.count) [footer addObject:[NSString stringWithFormat:@"%@ GHz", [ghz componentsJoinedByString:@" / "]]];
    else if (haveFreq) [footer addObject:@"--"];
    else [footer addObject:split];
    if (_available & ErhaiAvailableCpuTemp) {
        [footer addObject:details.cpuTempValid ? [NSString stringWithFormat:@"%.0f°C", details.cpuTempC] : @"--"];
    }
    setText(_cpuFreqLabel, [footer componentsJoinedByString:@" · "]);

    if (_expandAllDetails) {
        setText(_cpuKvLoadVal, details.loadValid
            ? [NSString stringWithFormat:(details.load[0] >= 10.0 ? @"%.1f / %.1f / %.1f" : @"%.2f / %.2f / %.2f"),
               details.load[0], details.load[1], details.load[2]] : @"--");
        setText(_cpuKvSplitVal, split);
        for (unsigned i = 0; i < details.clusterCount; ++i) {
            ErhaiClusterInfo c = details.clusters[i];
            NSString *name = [self clusterName:c.nameIndex];
            [_cpuDetail setKey:haveFreq && c.cores ? [NSString stringWithFormat:@"%@ ×%u", name, c.cores] : name
                         ofRow:_cpuKvCluster[i]];
            NSString *value;
            if (c.freqValid) value = [NSString stringWithFormat:@"%.2f / %.2f GHz", c.mhz / 1000.0, c.limitMhz / 1000.0];
            else if (haveFreq) value = @"--";
            else value = [NSString stringWithFormat:LPop(@"panel.cpu.cores"), c.cores];
            setText(_cpuKvCluster[i], value);
        }
    }

    int pLevel = details.pressureValid ? details.pressureLevel : 1;
    NSColor *pColor = pressureColorForLevel(pLevel);
    _memSymbolView.contentTintColor = pColor;
    _memPressureDot.dotColor = pColor;
    _memBarView.barColor = pColor;
    NSString *pText = localizedPressureShort(pLevel);
    setText(_memPressureLabel, pText);
    if (!(mem.valid && mem.totalBytes > 0)) {
        setText(_memPctLabel, @"--");
        setText(_memUsedLabel, @"--");
        [self placeMemoryRow];
        return;
    }
    setText(_memPctLabel, [NSString stringWithFormat:@"%d%%", (int)llround(erhai_clamp_percent(mem.usedPercent))]);
    uint64_t activeUsed = mem.usedBytes > mem.compressedBytes ? (mem.usedBytes - mem.compressedBytes) : 0;
    _memBarView.primaryFraction = (double)activeUsed / (double)mem.totalBytes;
    _memBarView.secondaryFraction = (double)mem.compressedBytes / (double)mem.totalBytes;
    [_memBarView setNeedsDisplay:YES];
    setText(_memUsedLabel, [NSString stringWithFormat:@"%@ / %@ GB", formatGiBValue(mem.usedBytes),
                            formatGiBValue(mem.totalBytes)]);
    [self placeMemoryRow];
    if (_expandAllDetails) {
        setText(_memKvAppVal, formatBytesCompact(mem.appBytes));
        setText(_memKvWiredVal, formatBytesCompact(mem.wiredBytes));
        setText(_memKvCompVal, formatBytesCompact(mem.compressedBytes));
        setText(_memKvAvailSwapVal, [NSString stringWithFormat:@"%@ / %@ GB", formatGiBValue(mem.availableBytes),
                                     formatGiBValue(details.swapValid ? details.swapUsedBytes : 0)]);
    }
}

// Pressure at the right of the memory tile's bottom row behind its dot; used / total takes the rest.
- (void)placeMemoryRow {
    CGFloat right = kTileWidth - 11.0;
    CGFloat pW = labelWidth(_memPressureLabel, _memPressureLabel.stringValue);
    _memPressureLabel.frame = NSMakeRect(right - pW, 64.0, pW, 15.0);
    _memPressureDot.frame = NSMakeRect(right - pW - 8.5, 68.0, 6.5, 6.5);
    _memUsedLabel.frame = NSMakeRect(11.0, 64.0, MAX(0.0, right - pW - kMemRowGap - 11.0), 15.0);
}

- (void)refreshNetwork:(ErhaiNetSample)net
               details:(ErhaiMenuDetails)details
                    rx:(const double *)rxHistory
                    tx:(const double *)txHistory
                 count:(unsigned)netCount {
    char rxBuf[24] = "0 KB/s";
    char txBuf[24] = "0 KB/s";
    if (net.valid) {
        erhai_format_net_rate(net.rxBytesPerSec, rxBuf, sizeof(rxBuf));
        erhai_format_net_rate(net.txBytesPerSec, txBuf, sizeof(txBuf));
    }
    setText(_netDownValueLabel, [NSString stringWithUTF8String:rxBuf]);
    setText(_netUpValueLabel, [NSString stringWithUTF8String:txBuf]);

    NSString *symName = @"network";
    NSString *kindKey = @"panel.net.offline";
    if (net.activeLink) {
        switch (net.primaryKind) {
            case ErhaiNetLinkWiFi: symName = @"wifi"; kindKey = @"panel.net.wifi"; break;
            case ErhaiNetLinkCellular: symName = @"antenna.radiowaves.left.and.right"; kindKey = @"panel.net.cellular"; break;
            case ErhaiNetLinkUSB: kindKey = @"panel.net.usb"; break;
            case ErhaiNetLinkEthernet:
            case ErhaiNetLinkNone: kindKey = @"panel.net.ethernet"; break;
        }
    }
    setSymbol(_netSymbolView, symName, 12.0);
    _netSymbolView.contentTintColor = net.activeLink ? [NSColor controlAccentColor] : [NSColor tertiaryLabelColor];
    _netKindPill.text = LPop(kindKey);
    _netKindPill.pillStyle = net.activeLink ? ErhaiPillStyleAccentSubtle : ErhaiPillStyleNeutral;
    _netKindPill.frame = NSMakeRect(NSMaxX(_netTitleLabel.frame) + 6.0, 10.0, [_netKindPill fittedWidth], 15.0);
    setText(_netSessionLabel, [NSString stringWithFormat:LPop(@"panel.net.session"),
                               formatBytesCompact(net.sessionRxBytes), formatBytesCompact(net.sessionTxBytes)]);

    double rxPeak = erhai_sparkline_peak(rxHistory, netCount, 65536.0);
    double txPeak = erhai_sparkline_peak(txHistory, netCount, 65536.0);
    [_netSparkView setPrimarySamples:rxHistory secondary:txHistory count:netCount
                            maxScale:(rxPeak >= txPeak ? rxPeak : txPeak)];
    if (!_expandAllDetails) return;
    NSString *ipText = details.primaryIpv4[0] ? [NSString stringWithUTF8String:details.primaryIpv4] : nil;
    if (net.primaryInterface[0] && ipText) {
        setText(_netKvIfaceVal, [NSString stringWithFormat:@"%s · %@", net.primaryInterface, ipText]);
    } else {
        setText(_netKvIfaceVal, details.activeIfList[0] ? [NSString stringWithUTF8String:details.activeIfList] : @"--");
    }
    setText(_netKvPacketsVal, [NSString stringWithFormat:LPop(@"panel.net.packets.val"),
                               formatPacketCount(net.totalRxPackets), formatPacketCount(net.totalTxPackets),
                               formatPacketCount(net.totalErrors)]);
}

- (void)refreshHardware:(ErhaiMenuDetails)details {
    if (!_hwKvGpuVal.hidden) {
        NSMutableArray *gpu = [NSMutableArray array];
        if (_model.gpuName) [gpu addObject:_model.gpuName];
        if (_available & ErhaiAvailableGpuFreq) {
            if (!details.gpuFreqValid) [gpu addObject:@"--"];
            else if (details.gpuLimitMhz > 0 && details.gpuLimitMhz < details.gpuMaxMhz)
                [gpu addObject:[NSString stringWithFormat:@"%.0f/%.0f MHz", details.gpuLimitMhz, details.gpuMaxMhz]];
            else [gpu addObject:[NSString stringWithFormat:@"%.0f MHz", details.gpuMaxMhz]];
        }
        setText(_hwKvGpuVal, [gpu componentsJoinedByString:@" · "]);
    }

    NSMutableArray *display = [NSMutableArray array];
    if (details.displayValid) {
        [display addObject:details.displayRefreshHz >= 1.0
            ? [NSString stringWithFormat:@"%u×%u @ %.0f Hz", details.displayWidthPx, details.displayHeightPx,
               details.displayRefreshHz]
            : [NSString stringWithFormat:@"%u×%u", details.displayWidthPx, details.displayHeightPx]];
    }
    if (_available & ErhaiAvailableBrightness) {
        [display addObject:details.brightnessValid
            ? [NSString stringWithFormat:LPop(@"panel.hw.brightness"), details.brightnessPct] : @"--"];
    }
    setText(_hwKvDisplayVal, display.count ? [display componentsJoinedByString:@" · "] : @"--");

    setText(_hwKvStorageVal, details.storageValid
        ? [NSString stringWithFormat:LPop(@"panel.hw.storageFmt"), formatBytesCompact(details.storageUsedBytes),
           formatBytesCompact(details.storageTotalBytes)] : @"--");

    if (details.uptimeValid) {
        char upBuf[48] = "";
        BOOL zh = [[[NSBundle mainBundle] preferredLocalizations].firstObject hasPrefix:@"zh"];
        if (zh) erhai_format_uptime_zh(details.uptimeSeconds, upBuf, sizeof(upBuf));
        else erhai_format_uptime_en(details.uptimeSeconds, upBuf, sizeof(upBuf));
        setText(_hwKvSysVal, [NSString stringWithFormat:LPop(@"panel.hw.uptimeFmt"),
                              [NSString stringWithUTF8String:upBuf] ?: @"--",
                              details.kernelRelease[0] ? [NSString stringWithUTF8String:details.kernelRelease] : @"?"]);
    } else {
        setText(_hwKvSysVal, @"--");
    }
}

- (void)refreshPower:(ErhaiPowerSample)power
             details:(ErhaiMenuDetails)details
        thermalState:(NSProcessInfoThermalState)thermalState {
    _thermalDot.dotColor = thermalDotColor(thermalState);
    NSString *thStateText = localizedThermalLabel(thermalState);
    setText(_thermalLabel, power.temperatureValid
        ? [NSString stringWithFormat:LPop(@"panel.thermal.withTemp"), thStateText, power.temperatureC]
        : [NSString stringWithFormat:LPop(@"panel.thermal.only"), thStateText]);
    [self placePowerRow];
    CGFloat rightEdge = kInnerWidth - 12.0;

    if (_expandAllDetails) {
        NSMutableArray *therm = [NSMutableArray array];
        if (_available & ErhaiAvailableCpuTemp) {
            [therm addObject:details.cpuTempValid
                ? [NSString stringWithFormat:LPop(@"panel.power.val.cpuTemp"), details.cpuTempC] : @"--"];
        }
        if (_available & ErhaiAvailableSpeedLimit) {
            [therm addObject:details.speedLimitValid
                ? [NSString stringWithFormat:LPop(@"panel.power.val.cap"), details.speedLimitPct] : @"--"];
        }
        [therm addObject:thStateText];
        setText(_powerKvThermVal, [therm componentsJoinedByString:@" · "]);
    }

    if (!power.valid) {
        setText(_powerStateLabel, LPop(@"panel.power.unavailable"));
        _powerBadgePill.hidden = YES;
        _powerBarView.primaryFraction = 0.0;
        [_powerBarView setNeedsDisplay:YES];
        setText(_powerTimeLabel, @"--");
        setText(_powerKvInVal, @"--");
        setText(_powerKvBattSysVal, @"--");
        return;
    }

    _powerBadgePill.hidden = NO;
    double inW = (double)power.systemPowerInMw / 1000.0;
    if (inW <= 0.05 && power.online && power.batteryPowerMw > 0) inW = (double)power.batteryPowerMw / 1000.0;
    double loadW = power.systemLoadMw > 0 ? (double)power.systemLoadMw / 1000.0
                                          : fabs((double)power.batteryPowerMw) / 1000.0;
    NSString *rawDesc = power.adapterDescription[0] ? [NSString stringWithUTF8String:power.adapterDescription] : @"";
    BOOL marked = _model.fastChargeMarker.length > 0 &&
                  [rawDesc rangeOfString:_model.fastChargeMarker options:NSCaseInsensitiveSearch].location != NSNotFound;
    BOOL isFast = power.batteryInstalled && power.online && (marked || inW >= 18.0 || power.adapterWatts >= 18);

    NSString *battSym = @"battery.100percent";
    NSColor *gaugeColor = [NSColor systemGreenColor];
    if (!power.batteryInstalled) {
        battSym = @"powerplug";
    } else if (power.charging) {
        battSym = @"battery.100percent.bolt";
        gaugeColor = isFast ? [NSColor systemMintColor] : [NSColor systemGreenColor];
    } else if (power.online) {
        battSym = @"powerplug";
    } else if (power.percent < 15) {
        battSym = @"battery.0percent";
        gaugeColor = [NSColor systemRedColor];
    } else if (power.percent < 25) {
        battSym = @"battery.25percent";
        gaugeColor = [NSColor systemOrangeColor];
    } else if (power.percent < 60) {
        battSym = @"battery.50percent";
    } else if (power.percent < 85) {
        battSym = @"battery.75percent";
    }
    setSymbol(_powerSymbolView, battSym, 13.0);
    _powerSymbolView.contentTintColor = gaugeColor;

    NSString *stateKey = !power.batteryInstalled ? @"panel.power.externalOnly"
                       : power.charging ? @"panel.power.charging"
                       : power.online && power.fullyCharged ? @"panel.power.full"
                       : power.online ? @"panel.power.external" : @"panel.power.battery";
    setText(_powerStateLabel, [NSString stringWithFormat:LPop(stateKey), power.percent]);

    if (!power.batteryInstalled) {
        _powerBadgePill.symbolName = nil;
        _powerBadgePill.text = [NSString stringWithFormat:LPop(@"panel.power.systemBadge"), formatWatts(loadW > 0 ? loadW : inW)];
        _powerBadgePill.pillStyle = ErhaiPillStyleNeutral;
    } else if (power.online) {
        NSString *tag = rawDesc.length > 0 ? rawDesc
                      : (isFast ? LPop(@"panel.power.fastTag") : LPop(@"panel.power.usbTag"));
        double displayW = inW > 0.05 ? inW : (double)power.adapterWatts;
        _powerBadgePill.symbolName = @"bolt.fill";
        _powerBadgePill.text = [NSString stringWithFormat:@"%@ · %@", truncateComposedString(tag, 10), formatWatts(displayW)];
        _powerBadgePill.pillStyle = isFast ? ErhaiPillStyleFastCharge : ErhaiPillStyleNeutral;
    } else {
        _powerBadgePill.symbolName = nil;
        _powerBadgePill.text = [NSString stringWithFormat:LPop(@"panel.power.drawBadge"), formatWatts(loadW)];
        _powerBadgePill.pillStyle = ErhaiPillStyleNeutral;
    }
    CGFloat badgeW = MIN(148.0, [_powerBadgePill fittedWidth]);
    _powerBadgePill.frame = NSMakeRect(rightEdge - badgeW, 10.0, badgeW, 18.0);
    _powerStateLabel.frame = NSMakeRect(34.0, 10.0, MAX(108.0, NSMinX(_powerBadgePill.frame) - 38.0), 18.0);

    if (power.batteryInstalled) {
        _powerBarView.barColor = gaugeColor;
        _powerBarView.primaryFraction = erhai_clamp_percent((double)power.percent) / 100.0;
        [_powerBarView setNeedsDisplay:YES];
        NSString *timeStr;
        if (power.charging) {
            timeStr = formatTimeRemaining(power.timeToFullMin, YES) ?: LPop(@"panel.power.chargingSub");
        } else if (power.online) {
            timeStr = LPop(@"panel.power.externalSub");
        } else {
            timeStr = formatTimeRemaining(power.timeToEmptyMin, NO) ?: LPop(@"panel.power.batterySub");
        }
        setText(_powerTimeLabel, timeStr);
    }

    if (_expandAllDetails) {
        BOOL onInput = power.online || !power.batteryInstalled;
        [_powerDetail setKey:LPop(onInput ? @"panel.power.kv.input" : @"panel.power.kv.cell") ofRow:_powerKvInVal];
        double v = (onInput ? (double)power.systemVoltageInMv : (double)power.voltageMv) / 1000.0;
        double a = (onInput ? (double)power.systemCurrentInMa : fabs((double)power.amperageMa)) / 1000.0;
        setText(_powerKvInVal, [NSString stringWithFormat:@"%.2f V · %.2f A", v, a]);
        double battW = (double)power.batteryPowerMw / 1000.0;
        NSString *sign = battW > 0.05 ? @"+" : (battW < -0.05 ? @"-" : @"");
        setText(_powerKvBattSysVal, [NSString stringWithFormat:LPop(@"panel.power.val.battSys"), sign, fabs(battW), loadW]);
    }
}

@end
