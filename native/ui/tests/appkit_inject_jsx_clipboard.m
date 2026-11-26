#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#import <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
static NSPasteboard *private_board;
@interface NSPasteboard (TeyraPrivateClipboardTest)
+ (NSPasteboard *)teyraPrivateClipboardTest;
@end
@implementation NSPasteboard (TeyraPrivateClipboardTest)
+ (NSPasteboard *)teyraPrivateClipboardTest { return private_board; }
@end
static id find_input(id object,int depth){
 if(!object||depth>8)return nil;
 if([object respondsToSelector:@selector(accessibilityRole)]&&[[object accessibilityRole] isEqualToString:NSAccessibilityTextFieldRole])return object;
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren]){id found=find_input(child,depth+1);if(found)return found;}
 return nil;
}
static void pointer(NSWindow *window){
 NSPoint p=NSMakePoint(250,window.contentView.bounds.size.height-20);
 NSEvent *move=[NSEvent mouseEventWithType:NSEventTypeMouseMoved location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:1 clickCount:0 pressure:0];
 NSEvent *down=[NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:2 clickCount:1 pressure:1];
 NSEvent *up=[NSEvent mouseEventWithType:NSEventTypeLeftMouseUp location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:3 clickCount:1 pressure:0];
 [window makeKeyAndOrderFront:nil];[window sendEvent:move];[window sendEvent:down];[window sendEvent:up];
}
static void select_two(NSWindow *window){
 NSEvent *shift=[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:NSEventModifierFlagShift timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:56];
 unichar left=NSLeftArrowFunctionKey;NSString *arrow=[NSString stringWithCharacters:&left length:1];
 NSEvent *move=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:NSEventModifierFlagShift timestamp:0 windowNumber:window.windowNumber context:nil characters:arrow charactersIgnoringModifiers:arrow isARepeat:NO keyCode:123];
 NSEvent *unshift=[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:56];
 [window sendEvent:shift];[window sendEvent:move];[window sendEvent:move];[window sendEvent:unshift];
}
static void shortcut(NSWindow *window,NSString *letter,unsigned short code){
 NSEvent *modifier=[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:NSEventModifierFlagCommand timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:55];
 NSEvent *event=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:NSEventModifierFlagCommand timestamp:0 windowNumber:window.windowNumber context:nil characters:letter charactersIgnoringModifiers:letter isARepeat:NO keyCode:code];
 NSEvent *release=[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:55];
 [window sendEvent:modifier];[window sendEvent:event];[window sendEvent:release];
}
static BOOL focused(id input){
 return input&&(![input respondsToSelector:@selector(isAccessibilityFocused)]||[(id<NSAccessibility>)input isAccessibilityFocused]);
}
__attribute__((constructor)) static void inject(void){
 dispatch_async(dispatch_get_main_queue(),^{
  private_board=[NSPasteboard pasteboardWithUniqueName];
  Method original=class_getClassMethod([NSPasteboard class],@selector(generalPasteboard));
  Method replacement=class_getClassMethod([NSPasteboard class],@selector(teyraPrivateClipboardTest));
  if(!private_board||!original||!replacement)exit(2);
  method_exchangeImplementations(original,replacement);
  __block int attempts=0,stage=0;
  [NSTimer scheduledTimerWithTimeInterval:0.05 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows){
    id input=find_input(window.contentView,0);
    if(!input)continue;
    id value=[input accessibilityValue];
    if(stage==0){pointer(window);stage=1;}
    else if(stage==1&&focused(input)){select_two(window);stage=2;}
    else if(stage==2&&[[input accessibilitySelectedText] isEqualToString:@"😀b"]){shortcut(window,@"c",8);stage=3;}
    else if(stage==3&&[[private_board stringForType:NSPasteboardTypeString] isEqualToString:@"😀b"]){shortcut(window,@"x",7);stage=4;}
    else if(stage==4&&[value isEqualToString:@"a"]){shortcut(window,@"v",9);stage=5;}
    else if(stage==5&&[value isEqualToString:@"a😀b"]){shortcut(window,@"z",6);stage=6;}
    else if(stage==6&&[value isEqualToString:@"a"]){shortcut(window,@"z",6);stage=7;}
    else if(stage==7&&[value isEqualToString:@"a😀b"]){shortcut(window,@"a",0);stage=8;}
    else if(stage==8&&[[input accessibilitySelectedText] isEqualToString:@"a😀b"]){
     [timer invalidate];method_exchangeImplementations(original,replacement);[private_board releaseGlobally];private_board=nil;[window performClose:nil];return;
    }
   }
   if(++attempts>240){
    fprintf(stderr,"CLIPBOARD_INJECT_TIMEOUT stage=%d\n",stage);[timer invalidate];
    method_exchangeImplementations(original,replacement);[private_board releaseGlobally];private_board=nil;exit(1);
   }
  }];
 });
}
