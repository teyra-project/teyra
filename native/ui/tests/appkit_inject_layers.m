#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
static id find(id object,int depth,NSString *role,NSString *title){
 if(!object||depth>12)return nil;
 if([object respondsToSelector:@selector(accessibilityRole)]&&[[object accessibilityRole] isEqualToString:role]){
  if(!title)return object;
  if([object respondsToSelector:@selector(accessibilityTitle)]&&[[object accessibilityTitle] isEqualToString:title])return object;
 }
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren]){id found=find(child,depth+1,role,title);if(found)return found;}
 return nil;
}
static void after(int ms,dispatch_block_t block){dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)ms*NSEC_PER_MSEC),dispatch_get_main_queue(),block);}
static void fail(const char *message){fprintf(stderr,"LAYERS_INJECT_%s\n",message);exit(3);}
static NSRect frame_of(NSWindow *window,NSString *role,NSString *title){
 id element=find(window.contentView,0,role,title);if(!element){fprintf(stderr,"missing %s\n",title.UTF8String);fail("ELEMENT");}
 return [window convertRectFromScreen:[element accessibilityFrame]];
}
static void press(NSWindow *window,NSString *title){
 id button=find(window.contentView,0,NSAccessibilityButtonRole,title);
 if(!button||![button accessibilityPerformPress]){fprintf(stderr,"cannot press %s\n",title.UTF8String);fail("PRESS");}
}
static void mouse(NSWindow *window,NSEventType type,NSPoint p,int number){
 [window sendEvent:[NSEvent mouseEventWithType:type location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:number clickCount:type==NSEventTypeMouseMoved?0:1 pressure:type==NSEventTypeLeftMouseUp||type==NSEventTypeMouseMoved?0:1]];
}
static void click(NSWindow *window,NSPoint p){
 mouse(window,NSEventTypeMouseMoved,p,1);mouse(window,NSEventTypeLeftMouseDown,p,2);mouse(window,NSEventTypeLeftMouseUp,p,3);
}
static void key(NSWindow *window,unsigned short code,NSString *characters){
 [window sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:characters charactersIgnoringModifiers:characters isARepeat:NO keyCode:code]];
 [window sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyUp location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:characters charactersIgnoringModifiers:characters isARepeat:NO keyCode:code]];
}
__attribute__((constructor)) static void inject(void){
 dispatch_async(dispatch_get_main_queue(),^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows){
    if(!find(window.contentView,0,NSAccessibilityButtonRole,@"Выбор: "))continue;
    [timer invalidate];[window makeKeyAndOrderFront:nil];
    after(100,^{press(window,@"Вторая");press(window,@"Выбор: ");});
    after(300,^{NSRect r=frame_of(window,NSAccessibilityButtonRole,@"Вариант Б");click(window,NSMakePoint(NSMidX(r),NSMidY(r)));});
    after(500,^{press(window,@"Выбор: Б");});
    after(700,^{
     if(!find(window.contentView,0,NSAccessibilityButtonRole,@"Вариант А"))fail("MENU_REOPEN");
     NSRect r=frame_of(window,NSAccessibilityButtonRole,@"Под меню");click(window,NSMakePoint(NSMidX(r),NSMidY(r)));
    });
    after(900,^{
     if(find(window.contentView,0,NSAccessibilityButtonRole,@"Вариант А"))fail("MENU_STILL_OPEN");
     press(window,@"Диалог");
    });
    after(1100,^{key(window,53,@"\x1b");});
    after(1300,^{press(window,@"Диалог");});
    after(1500,^{NSRect r=frame_of(window,NSAccessibilityButtonRole,@"Да");click(window,NSMakePoint(NSMidX(r),NSMidY(r)));});
    after(1700,^{
     NSRect r=frame_of(window,NSAccessibilityTextFieldRole,nil);NSPoint start=NSMakePoint(NSMinX(r)+9+(NSWidth(r)-18)*0.25,NSMidY(r));
     mouse(window,NSEventTypeMouseMoved,start,1);mouse(window,NSEventTypeLeftMouseDown,start,2);
     NSPoint end=NSMakePoint(NSMaxX(r)-2,NSMidY(r));mouse(window,NSEventTypeLeftMouseDragged,end,3);mouse(window,NSEventTypeLeftMouseUp,end,4);
    });
    after(1900,^{key(window,123,[NSString stringWithFormat:@"%C",(unichar)NSLeftArrowFunctionKey]);});
    after(2200,^{[window performClose:nil];});
    return;
   }
   if(++attempts>400){[timer invalidate];fail("TIMEOUT");}
  }];
 });
}
