#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
static int find_value(id object,int depth){
 if(!object||depth>8)return 0;
 if([object respondsToSelector:@selector(accessibilityValue)]){id value=[object accessibilityValue];if([value isKindOfClass:[NSString class]]&&[value isEqualToString:@"Count: 1"])return 1;}
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren])if(find_value(child,depth+1))return 1;
 return 0;
}
__attribute__((constructor)) static void trigger(void){
 dispatch_async(dispatch_get_main_queue(), ^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows)if(find_value(window.contentView,0)){[timer invalidate];[window performClose:nil];return;}
   if(++attempts>400){fprintf(stderr,"ASYNC_UI_TIMEOUT\n");[timer invalidate];exit(1);}
  }];
 });
}
