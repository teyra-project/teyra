#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#import <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
// The test never touches the user's clipboard: generalPasteboard is replaced by a private board.
static NSPasteboard *private_board;
@interface NSPasteboard (VeyraPrivateEditorTest)
+ (NSPasteboard *)veyraPrivateEditorTest;
@end
@implementation NSPasteboard (VeyraPrivateEditorTest)
+ (NSPasteboard *)veyraPrivateEditorTest { return private_board; }
@end
static Method original,replacement;
static void restore_board(void){if(private_board){method_exchangeImplementations(original,replacement);[private_board releaseGlobally];private_board=nil;}}
static void fail(const char *message){fprintf(stderr,"EDITOR_INJECT_%s\n",message);restore_board();exit(3);}
static id find(id object,int depth,NSString *role){
 if(!object||depth>12)return nil;
 if([object respondsToSelector:@selector(accessibilityRole)]&&[[object accessibilityRole] isEqualToString:role])return object;
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren]){id found=find(child,depth+1,role);if(found)return found;}
 return nil;
}
static void after(int ms,dispatch_block_t block){dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)ms*NSEC_PER_MSEC),dispatch_get_main_queue(),block);}
static void mouse(NSWindow *window,NSEventType type,NSPoint p,int clicks){
 [window sendEvent:[NSEvent mouseEventWithType:type location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:0 clickCount:clicks pressure:type==NSEventTypeLeftMouseDown?1:0]];
}
static void click(NSWindow *window,NSPoint p,int clicks){
 mouse(window,NSEventTypeMouseMoved,p,0);mouse(window,NSEventTypeLeftMouseDown,p,clicks);mouse(window,NSEventTypeLeftMouseUp,p,clicks);
}
static void flags(NSWindow *window,NSEventModifierFlags modifiers){
 [window sendEvent:[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:modifiers timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:modifiers&NSEventModifierFlagCommand?55:56]];
}
static void key(NSWindow *window,unsigned short code,NSString *characters,NSEventModifierFlags modifiers){
 if(modifiers)flags(window,modifiers);
 [window sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:modifiers timestamp:0 windowNumber:window.windowNumber context:nil characters:characters charactersIgnoringModifiers:characters isARepeat:NO keyCode:code]];
 [window sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyUp location:NSZeroPoint modifierFlags:modifiers timestamp:0 windowNumber:window.windowNumber context:nil characters:characters charactersIgnoringModifiers:characters isARepeat:NO keyCode:code]];
 if(modifiers)flags(window,0);
}
static NSString *function_key(unichar value){return [NSString stringWithCharacters:&value length:1];}
// Characters arrive as ordinary key presses. A direct IME commit outside a key
// press leaves AppKit expecting it to finish, and the next key press is lost.
static void type(NSWindow *window,NSString *text){
 for(NSUInteger i=0;i<text.length;i++){key(window,0,[text substringWithRange:NSMakeRange(i,1)],0);}
}
static void commit(NSWindow *window,NSString *text){
 id responder=window.firstResponder;
 if(![responder respondsToSelector:@selector(setMarkedText:selectedRange:replacementRange:)])fail("RESPONDER");
 [(id<NSTextInputClient>)responder setMarkedText:text selectedRange:NSMakeRange(text.length,0) replacementRange:NSMakeRange(NSNotFound,0)];
 [(id<NSTextInputClient>)responder insertText:text replacementRange:NSMakeRange(NSNotFound,0)];
}
__attribute__((constructor)) static void inject(void){
 dispatch_async(dispatch_get_main_queue(),^{
  private_board=[NSPasteboard pasteboardWithUniqueName];
  original=class_getClassMethod([NSPasteboard class],@selector(generalPasteboard));
  replacement=class_getClassMethod([NSPasteboard class],@selector(veyraPrivateEditorTest));
  method_exchangeImplementations(original,replacement);
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows){
    id editor=find(window.contentView,0,NSAccessibilityTextFieldRole);if(!editor)continue;
    [timer invalidate];[window makeKeyAndOrderFront:nil];
    NSRect r=[window convertRectFromScreen:[editor accessibilityFrame]];
    NSPoint lineEnd=NSMakePoint(NSMaxX(r)-8,NSMaxY(r)-6);
    unichar left=NSLeftArrowFunctionKey,right=NSRightArrowFunctionKey;
    after(150,^{click(window,lineEnd,1);});
    after(300,^{type(window,@" ok");});
    after(400,^{key(window,36,@"\r",0);});
    after(500,^{type(window,@"abc");});
    after(600,^{key(window,123,function_key(left),NSEventModifierFlagShift);key(window,123,function_key(left),NSEventModifierFlagShift);});
    after(700,^{key(window,8,@"c",NSEventModifierFlagCommand);});
    after(800,^{key(window,124,function_key(right),NSEventModifierFlagCommand);});
    after(900,^{key(window,9,@"v",NSEventModifierFlagCommand);});
    after(1000,^{key(window,48,@"\t",0);});
    after(1100,^{type(window,@"z");});
    after(1200,^{key(window,6,@"z",NSEventModifierFlagCommand);});
    after(1300,^{key(window,6,@"z",NSEventModifierFlagCommand|NSEventModifierFlagShift);});
    after(1450,^{click(window,lineEnd,1);click(window,lineEnd,2);});
    after(1600,^{commit(window,@"да");});
    after(1700,^{
     NSPoint middle=NSMakePoint(NSMidX(r),NSMidY(r));mouse(window,NSEventTypeMouseMoved,middle,0);
     CGEventRef event=CGEventCreateScrollWheelEvent(NULL,kCGScrollEventUnitPixel,1,-40);
     NSEvent *wheel=[NSEvent eventWithCGEvent:event];CFRelease(event);[window.contentView scrollWheel:wheel];
    });
    after(1950,^{restore_board();[window performClose:nil];});
    return;
   }
   if(++attempts>400){[timer invalidate];fail("TIMEOUT");}
  }];
 });
}
