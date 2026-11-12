#import <Cocoa/Cocoa.h>
#import <dispatch/dispatch.h>
#include <stdio.h>
#include <stdlib.h>
static id find(id object,int depth,NSString *role,NSString *suffix){
 if(!object||depth>14)return nil;
 if([object respondsToSelector:@selector(accessibilityRole)]&&[[object accessibilityRole] isEqualToString:role]){
  if(!suffix)return object;
  if([object respondsToSelector:@selector(accessibilityTitle)]&&[[object accessibilityTitle] hasSuffix:suffix])return object;
  if([object respondsToSelector:@selector(accessibilityValue)]){id value=[object accessibilityValue];if([value isKindOfClass:[NSString class]]&&[value hasSuffix:suffix])return object;}
 }
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren]){id found=find(child,depth+1,role,suffix);if(found)return found;}
 return nil;
}
// Prints the window's static texts to stderr, to explain a failed check.
static void dump(id object,int depth){
 if(!object||depth>16)return;
 if([object respondsToSelector:@selector(accessibilityRole)]&&[[object accessibilityRole] isEqualToString:NSAccessibilityStaticTextRole]&&[object respondsToSelector:@selector(accessibilityValue)]){
  id value=[object accessibilityValue];if([value isKindOfClass:[NSString class]])fprintf(stderr,"text: %s\n",[value UTF8String]);
 }
 if([object respondsToSelector:@selector(accessibilityChildren)])for(id child in [object accessibilityChildren])dump(child,depth+1);
}
static void after(int ms,dispatch_block_t block){dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)ms*NSEC_PER_MSEC),dispatch_get_main_queue(),block);}
static void fail(const char *message){fprintf(stderr,"CONTOUR_INJECT_%s\n",message);exit(3);}
static void press(NSWindow *window,NSString *suffix){
 id button=find(window.contentView,0,NSAccessibilityButtonRole,suffix);
 if(!button||![button accessibilityPerformPress]){fprintf(stderr,"cannot press %s\n",suffix.UTF8String);fail("PRESS");}
}
static void mouse(NSWindow *window,NSEventType type,NSPoint p){
 [window sendEvent:[NSEvent mouseEventWithType:type location:p modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:type==NSEventTypeLeftMouseDown?1:0]];
}
static void key(NSWindow *window,unsigned short code,NSString *characters,NSEventModifierFlags modifiers){
 if(modifiers)[window sendEvent:[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:modifiers timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:55]];
 [window sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:modifiers timestamp:0 windowNumber:window.windowNumber context:nil characters:characters charactersIgnoringModifiers:characters isARepeat:NO keyCode:code]];
 [window sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyUp location:NSZeroPoint modifierFlags:modifiers timestamp:0 windowNumber:window.windowNumber context:nil characters:characters charactersIgnoringModifiers:characters isARepeat:NO keyCode:code]];
 if(modifiers)[window sendEvent:[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:55]];
}
static void type(NSWindow *window,NSString *text){for(NSUInteger i=0;i<text.length;i++)key(window,0,[text substringWithRange:NSMakeRange(i,1)],0);}
__attribute__((constructor)) static void inject(void){
 // Child processes such as git must not load this probe library.
 unsetenv("DYLD_INSERT_LIBRARIES");
 dispatch_async(dispatch_get_main_queue(),^{
  __block int attempts=0;
  [NSTimer scheduledTimerWithTimeInterval:0.03 repeats:YES block:^(NSTimer *timer){
   for(NSWindow *window in NSApp.windows){
    if(!find(window.contentView,0,NSAccessibilityButtonRole,@"Разработка ▾"))continue;
    [timer invalidate];[window makeKeyAndOrderFront:nil];
    after(150,^{press(window,@"▸ src");});
    after(350,^{press(window,@"main.ts");});
    after(600,^{
     id editor=find(window.contentView,0,NSAccessibilityTextFieldRole,nil);if(!editor)fail("EDITOR");
     NSRect r=[window convertRectFromScreen:[editor accessibilityFrame]];NSPoint p=NSMakePoint(NSMaxX(r)-8,NSMaxY(r)-6);
     mouse(window,NSEventTypeMouseMoved,p);mouse(window,NSEventTypeLeftMouseDown,p);mouse(window,NSEventTypeLeftMouseUp,p);
    });
    after(750,^{type(window,@" // edit");});
    after(950,^{key(window,1,@"s",NSEventModifierFlagCommand);});
    after(1150,^{press(window,@"Разработка ▾");});
    after(1350,^{press(window,@"Продукт");});
    after(1550,^{
     if(!find(window.contentView,0,NSAccessibilityButtonRole,@"Показатели"))fail("PRODUCT_SECTIONS");
     press(window,@"Процессы");
    });
    after(1750,^{press(window,@"Продукт ▾");});
    after(1950,^{press(window,@"Разработка");});
    after(2200,^{
     if(!find(window.contentView,0,NSAccessibilityTextFieldRole,nil))fail("EDITOR_LOST");
     press(window,@"Git");
    });
    after(3000,^{
     NSString *texts[]={@"Ветка: main",@"Изменения: 1",@"src/main.ts",@" Первый коммит"};
     for(int i=0;i<4;i++)if(!find(window.contentView,0,NSAccessibilityStaticTextRole,texts[i])){fprintf(stderr,"missing %s\n",texts[i].UTF8String);dump(window.contentView,0);fail("GIT");}
     [window performClose:nil];
    });
    return;
   }
   if(++attempts>400){[timer invalidate];fail("TIMEOUT");}
  }];
 });
}
