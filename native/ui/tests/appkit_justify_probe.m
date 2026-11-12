#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static id find_button(id object,NSString *title,int depth){
 if(!object||depth>8)return nil;
 if([object respondsToSelector:@selector(accessibilityRole)]&&
    [object respondsToSelector:@selector(accessibilityTitle)]&&
    [[object accessibilityRole] isEqualToString:NSAccessibilityButtonRole]&&
    [[object accessibilityTitle] isEqualToString:title])return object;
 if([object respondsToSelector:@selector(accessibilityChildren)])
  for(id child in [object accessibilityChildren]){id result=find_button(child,title,depth+1);if(result)return result;}
 return nil;
}
__attribute__((constructor)) static void trigger(void){
 dispatch_async(dispatch_get_main_queue(), ^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows){
    NSView *view=window.contentView;id left=find_button(view,@"Left",0);id right=find_button(view,@"Right",0);
    if(left&&right){
     NSRect first=[left accessibilityFrame],second=[right accessibilityFrame];
     NSRect expectedFirst=[window convertRectToScreen:[view convertRect:NSMakeRect(60,0,60,0) toView:nil]];
     NSRect expectedSecond=[window convertRectToScreen:[view convertRect:NSMakeRect(130,0,80,0) toView:nil]];
     CGFloat localCenter=view.isFlipped?70:view.bounds.size.height-70;
     NSRect expectedCenter=[window convertRectToScreen:[view convertRect:NSMakeRect(0,localCenter,0,0) toView:nil]];
     if(fabs(first.origin.x-expectedFirst.origin.x)>1||fabs(first.size.width-60)>1||
        fabs(second.origin.x-expectedSecond.origin.x)>1||fabs(second.size.width-80)>1||
        fabs(NSMidY(first)-expectedCenter.origin.y)>1||fabs(NSMidY(second)-expectedCenter.origin.y)>1){
      fprintf(stderr,"JUSTIFY_AX_BOUNDS_MISMATCH first=(%.1f,%.1f,%.1f) second=(%.1f,%.1f,%.1f) expectedCenter=%.1f\n",first.origin.x,first.size.width,NSMidY(first),second.origin.x,second.size.width,NSMidY(second),expectedCenter.origin.y);exit(1);
     }
     if(![right accessibilityPerformPress]){fprintf(stderr,"JUSTIFY_AX_PRESS_FAILED\n");exit(1);}
     [timer invalidate];return;
    }
   }
   if(++attempts>400){fprintf(stderr,"JUSTIFY_AX_TIMEOUT\n");[timer invalidate];exit(1);}
  }];
 });
}
