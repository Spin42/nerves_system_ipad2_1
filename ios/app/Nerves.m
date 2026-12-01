/* SPDX-License-Identifier: GPL-2.0-only */
/* Home-screen launcher: one button that starts Nerves through the root helper. */
typedef signed char BOOL;
typedef unsigned long NSUInteger;
typedef struct { float x, y, width, height; } Rect;
extern id objc_getClass(const char *);
extern int UIApplicationMain(int, char **, id, id);
extern int fork(void);
extern int execve(const char *, char *const[], char *const[]);
extern int waitpid(int, int *, int);
extern void _exit(int);
__attribute__((objc_root_class))
@interface NSObject { id isa; }
+ (id)alloc;
+ (id)new;
- (id)init;
@end
@interface NSObject (NervesCalls)
+ (id)mainScreen;
+ (id)stringWithUTF8String:(const char *)s;
+ (id)colorWithRed:(float)r green:(float)g blue:(float)b alpha:(float)a;
+ (id)systemFontOfSize:(float)s;
+ (id)boldSystemFontOfSize:(float)s;
+ (id)imageNamed:(id)n;
+ (id)buttonWithType:(long)t;
- (Rect)bounds;
- (id)initWithFrame:(Rect)r;
- (void)setBackgroundColor:(id)c;
- (void)setTextColor:(id)c;
- (void)setText:(id)t;
- (void)setFont:(id)f;
- (void)setNumberOfLines:(long)n;
- (void)setTextAlignment:(long)a;
- (void)setFrame:(Rect)r;
- (void)setContentMode:(long)m;
- (void)setImage:(id)i;
- (void)setTitle:(id)t forState:(NSUInteger)s;
- (void)setTitleColor:(id)c forState:(NSUInteger)s;
- (void)setEnabled:(BOOL)b;
- (void)addTarget:(id)t action:(SEL)a forControlEvents:(NSUInteger)e;
- (void)addSubview:(id)v;
- (void)setView:(id)v;
- (void)setRootViewController:(id)v;
- (void)makeKeyAndVisible;
@end
static id C(const char *n) { return objc_getClass(n); }
static id S(const char *s) { return [C("NSString") stringWithUTF8String:s]; }
static id color(float r,float g,float b) {return [C("UIColor") colorWithRed:r green:g blue:b alpha:1];}
@interface NervesApp : NSObject { id window; id status; id button; }
@end
@implementation NervesApp
- (BOOL)application:(id)application didFinishLaunchingWithOptions:(id)options {
    (void)application; (void)options;
    Rect screen=[[C("UIScreen") mainScreen] bounds];
    window=[[C("UIWindow") alloc] initWithFrame:screen];
    id view=[[C("UIView") alloc] initWithFrame:screen];
    [view setBackgroundColor:color(.07,.13,.20)];
    float width=screen.width, top=(screen.height-490)/2;
    id icon=[[C("UIImageView") alloc] initWithFrame:(Rect){(width-220)/2,top,220,180}];
    [icon setImage:[C("UIImage") imageNamed:S("logo.png")]];
    [icon setContentMode:1]; [view addSubview:icon];
    id title=[[C("UILabel") alloc] initWithFrame:(Rect){30,top+192,width-60,52}];
    [title setText:S("Nerves")]; [title setFont:[C("UIFont") boldSystemFontOfSize:36]];
    [title setTextAlignment:1]; [title setTextColor:color(1,1,1)]; [view addSubview:title];
    status=[[C("UILabel") alloc] initWithFrame:(Rect){50,top+254,width-100,110}];
    [status setText:S("Nerves on this iPad 2\nStarts from the internal flash.\nRestarting Nerves returns to iOS.")];
    [status setFont:[C("UIFont") systemFontOfSize:20]]; [status setNumberOfLines:4];
    [status setTextAlignment:1]; [status setTextColor:color(.78,.84,.90)]; [view addSubview:status];
    button=[C("UIButton") buttonWithType:1];
    [button setFrame:(Rect){(width-300)/2,top+390,300,60}];
    [button setBackgroundColor:color(.16,.55,.78)];
    [button setTitleColor:color(1,1,1) forState:0];
    [button setTitle:S("Start Nerves") forState:0];
    [button addTarget:self action:@selector(boot:) forControlEvents:64]; [view addSubview:button];
    id vc=[C("UIViewController") new]; [vc setView:view];
    [window setRootViewController:vc]; [window makeKeyAndVisible];
    return 1;
}
- (void)boot:(id)sender {
    (void)sender;
    int check=fork();
    if(check<0){[status setText:S("Could not verify the boot files. Try again.")];return;}
    if(check==0){
        char *args[]={"nerves-ipad2-helper","check",0};
        char *env[]={"PATH=/usr/bin:/bin:/usr/sbin:/sbin",0};
        execve("/usr/libexec/nerves-ipad2-helper",args,env);_exit(127);
    }
    /* The helper's exit status: 0 ready, 10 ready after installing the slot's
     * kernel, 77 unsupported flash, 80 no firmware on the Nerves disk. */
    int result=0;
    if(waitpid(check,&result,0)!=check||(result&0x7f)){
        [status setText:S("The boot helper stopped unexpectedly. Try again.")];return;
    }
    int code=(result>>8)&0xff;
    if(code==80){
        [status setText:S("No firmware is installed yet.\nInstall one from your computer;\nsee the README.")];return;
    }
    if(code==77){
        [status setText:S("This iPad's flash is not the one\nthis system supports. Nothing was\nchanged on the iPad.")];return;
    }
    if(code==75){
        [status setText:S("The Nerves partition is missing.\nRestart the iPad once after\ninstalling the package.")];return;
    }
    if(code!=0&&code!=10){
        [status setText:S("Nerves cannot start.\nRun the helper's check over SSH\nfor the reason.")];return;
    }
    int child=fork();
    if(child<0) {[status setText:S("Could not start the boot helper. Try again.")];return;}
    if(child==0){
        char *args[]={"nerves-ipad2-helper","boot",0};
        char *env[]={"PATH=/usr/bin:/bin:/usr/sbin:/sbin",0};
        execve("/usr/libexec/nerves-ipad2-helper",args,env);_exit(127);
    }
    [button setEnabled:0]; [button setTitle:S("Starting Nerves…") forState:0];
    if(code==10)
        [status setText:S("Installing this firmware's kernel.\nThe screen goes dark in about a minute,\nthen Nerves starts by itself.")];
    else
        [status setText:S("The screen will go dark.\nNerves starts by itself in about 20 seconds.")];
}
@end
int main(int argc,char **argv){
    return UIApplicationMain(argc,argv,0,S("NervesApp"));
}
