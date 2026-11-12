#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
static id find(id object,int depth,NSString *role,NSString *suffix){
 if(!object||depth>16)return nil;
 if([object respondsToSelector:@selector(accessibilityRole)]&&[[object accessibilityRole] isEqualToString:role]){
  if(!suffix)return object;
  if([object respondsToSelector:@selector(accessibilityTitle)]&&[[object accessibilityTitle] hasSuffix:suffix])return object;
  if([object respondsToSelector:@selector(accessibilityValue)]){id value=[object accessibilityValue];if([value isKindOfClass:[NSString class]]&&[value isEqualToString:suffix])return object;}
 }
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren]){id found=find(child,depth+1,role,suffix);if(found)return found;}
 return nil;
}
static void after(int ms,dispatch_block_t block){dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)ms*NSEC_PER_MSEC),dispatch_get_main_queue(),block);}
static void fail(const char *message){fprintf(stderr,"CONTOUR_SERVER_INJECT_%s\n",message);exit(3);}
static void press(NSWindow *window,NSString *suffix){
 id button=find(window.contentView,0,NSAccessibilityButtonRole,suffix);
 if(!button||![button accessibilityPerformPress]){fprintf(stderr,"cannot press %s\n",suffix.UTF8String);fail("PRESS");}
}
static void expect(NSWindow *window,NSString *text,BOOL present,const char *message){
 if((find(window.contentView,0,NSAccessibilityStaticTextRole,text)!=nil)!=present){fprintf(stderr,"text %s\n",text.UTF8String);fail(message);}
}
static void mouse(NSWindow *window,NSEventType type,NSPoint p){
 [window sendEvent:[NSEvent mouseEventWithType:type location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:type==NSEventTypeLeftMouseDown?1:0]];
}
static void key(NSWindow *window,NSString *characters){
 [window sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:characters charactersIgnoringModifiers:characters isARepeat:NO keyCode:0]];
 [window sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyUp location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:characters charactersIgnoringModifiers:characters isARepeat:NO keyCode:0]];
}
static void type(NSWindow *window,NSString *text){for(NSUInteger i=0;i<text.length;i++)key(window,[text substringWithRange:NSMakeRange(i,1)]);}
__attribute__((constructor)) static void inject(void){
 dispatch_async(dispatch_get_main_queue(),^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows){
    if(!find(window.contentView,0,NSAccessibilityButtonRole,@"Разработка ▾"))continue;
    [timer invalidate];[window makeKeyAndOrderFront:nil];
    after(300,^{press(window,@"Бизнес-модель");});
    after(600,^{expect(window,@"Запрос клиента",YES,"MAP_NODE");expect(window,@"Критично",YES,"MAP_PRIORITY");expect(window,@"● Тестовый проект",YES,"LINK");});
    after(700,^{press(window,@"Память");});
    after(1000,^{
     expect(window,@"Старая запись",YES,"MEMORY_LIST");
     id input=find(window.contentView,0,NSAccessibilityTextFieldRole,nil);if(!input)fail("MEMORY_INPUT");
     NSRect r=[window convertRectFromScreen:[input accessibilityFrame]];NSPoint p=NSMakePoint(NSMidX(r),NSMidY(r));
     mouse(window,NSEventTypeMouseMoved,p);mouse(window,NSEventTypeLeftMouseDown,p);mouse(window,NSEventTypeLeftMouseUp,p);
    });
    after(1150,^{type(window,@"Запись из окна");});
    after(1400,^{press(window,@"Добавить");});
    after(2600,^{expect(window,@"Запись из окна",YES,"ADDED");expect(window,@"Запись другого клиента",YES,"LIVE");press(window,@"Удалить");});
    after(3300,^{expect(window,@"Старая запись",NO,"REMOVED");press(window,@"Настройки");});
    after(3600,^{
     if(!find(window.contentView,0,NSAccessibilityButtonRole,@"Тестовый проект"))fail("PROJECTS");
     [window performClose:nil];
    });
    return;
   }
   if(++attempts>400){[timer invalidate];fail("TIMEOUT");}
  }];
 });
}
