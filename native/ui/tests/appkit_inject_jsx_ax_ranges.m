#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
static id find_input(id object,int depth){
 if(!object||depth>8)return nil;
 if([object respondsToSelector:@selector(accessibilityRole)]&&[[object accessibilityRole] isEqualToString:NSAccessibilityTextFieldRole])return object;
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren]){id found=find_input(child,depth+1);if(found)return found;}
 return nil;
}
static void change_range(NSWindow *window){
 id input=find_input(window.contentView,0);
 if(!input||![input respondsToSelector:@selector(setAccessibilitySelectedTextRange:)]){fprintf(stderr,"AX_RANGE_SETTER_UNAVAILABLE\n");exit(2);}
 [(id<NSAccessibility>)input setAccessibilitySelectedTextRange:NSMakeRange(1,2)];
}
static void verify_range(NSWindow *window){
 static int attempts=0;
 id input=find_input(window.contentView,0);
 if(input&&[input respondsToSelector:@selector(accessibilitySelectedText)]&&[input respondsToSelector:@selector(accessibilitySelectedTextRange)]){
  NSRange range=[(id<NSAccessibility>)input accessibilitySelectedTextRange];
  if([[input accessibilitySelectedText] isEqualToString:@"😀"]&&range.location==1&&range.length==2){
   [window performClose:nil];return;
  }
 }
 if(++attempts>80){fprintf(stderr,"AX_SELECTED_RANGE_TIMEOUT\n");exit(3);}
 dispatch_after(dispatch_time(DISPATCH_TIME_NOW,50*NSEC_PER_MSEC),dispatch_get_main_queue(),^{verify_range(window);});
}
__attribute__((constructor)) static void inject(void){
 dispatch_async(dispatch_get_main_queue(),^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows)if(find_input(window.contentView,0)){
    [timer invalidate];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,50*NSEC_PER_MSEC),dispatch_get_main_queue(),^{change_range(window);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,150*NSEC_PER_MSEC),dispatch_get_main_queue(),^{verify_range(window);});
    return;
   }
   if(++attempts>400){fprintf(stderr,"INPUT_INJECT_TIMEOUT\n");[timer invalidate];exit(1);}
  }];
 });
}
