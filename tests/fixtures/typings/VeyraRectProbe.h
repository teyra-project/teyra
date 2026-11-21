#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/NSObject.h>
#import <Foundation/NSRange.h>

@interface VeyraRectProbe : NSObject
- (CGRect)frame;
- (NSRange)range;
- (void)setFrame:(CGRect)value;
@end
