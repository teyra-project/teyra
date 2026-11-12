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
static void change_value(NSWindow *window){
 id input=find_input(window.contentView,0);
 if(!input||![input respondsToSelector:@selector(setAccessibilityValue:)]){fprintf(stderr,"AX_VALUE_SETTER_UNAVAILABLE\n");exit(2);}
 [(id<NSAccessibility>)input setAccessibilityValue:@"Доступ 😀"];
}
static void verify_value(NSWindow *window){
 id input=find_input(window.contentView,0);
 if(!input||![input respondsToSelector:@selector(accessibilityValue)]||![[input accessibilityValue] isEqualToString:@"Доступ 😀"]){fprintf(stderr,"AX_VALUE_NOT_UPDATED\n");exit(3);}
}
__attribute__((constructor)) static void inject(void){
 dispatch_async(dispatch_get_main_queue(),^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows)if(find_input(window.contentView,0)){
    [timer invalidate];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,50*NSEC_PER_MSEC),dispatch_get_main_queue(),^{change_value(window);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,150*NSEC_PER_MSEC),dispatch_get_main_queue(),^{verify_value(window);});
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,700*NSEC_PER_MSEC),dispatch_get_main_queue(),^{[window performClose:nil];});return;
   }
   if(++attempts>400){fprintf(stderr,"INPUT_INJECT_TIMEOUT\n");[timer invalidate];exit(1);}
  }];
 });
}
