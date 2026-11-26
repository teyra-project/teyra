#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/NSObject.h>
#import <Foundation/NSRange.h>

@interface TeyraRectProbe : NSObject
- (CGRect)frame;
- (NSRange)range;
- (void)setFrame:(CGRect)value;
@end
