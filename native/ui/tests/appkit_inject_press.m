#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
static id find_button(id object,int depth){
 if(!object||depth>8)return nil;
 if([object respondsToSelector:@selector(accessibilityRole)]&&[object respondsToSelector:@selector(accessibilityTitle)]&&[[object accessibilityRole] isEqualToString:NSAccessibilityButtonRole]&&[[object accessibilityTitle] isEqualToString:@"Нажми 😀 0"])return object;
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren]){id result=find_button(child,depth+1);if(result)return result;}
 return nil;
}
__attribute__((constructor)) static void trigger(void){
 dispatch_async(dispatch_get_main_queue(), ^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows){id button=find_button(window.contentView,0);if(button&&[button accessibilityPerformPress]){[timer invalidate];return;}}
   if(++attempts>400){fprintf(stderr,"INJECT_BUTTON_TIMEOUT\n");[timer invalidate];exit(1);}
  }];
 });
}
