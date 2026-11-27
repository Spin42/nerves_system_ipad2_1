/* SPDX-License-Identifier: GPL-2.0-only */
/* Root helper of the Nerves launcher for iPad2,1 on iOS 9.3.5 (13G36).
 *   check  verify the device and the installed boot files
 *   boot   verify, schedule wakes, provision the serial number and hand
 *          over to kloader
 * Installed setuid root; accepts nothing else. */
typedef __SIZE_TYPE__ size_t;
typedef unsigned int uint32_t;
typedef void FILE;
extern FILE *fopen(const char *,const char *);
extern size_t fread(void *,size_t,size_t,FILE *);
extern int fclose(FILE *);
extern void *malloc(size_t);
extern void free(void *);
extern int memcmp(const void *,const void *,size_t);
extern int strcmp(const char *,const char *);
extern unsigned char *CC_SHA256(const void *,uint32_t,unsigned char *);
extern int sysctlbyname(const char *,void *,size_t *,void *,size_t);
extern int setgid(unsigned int);
extern int setuid(unsigned int);
extern int getuid(void);
extern int open(const char *,int,...);
extern int dup2(int,int);
extern int close(int);
extern int fork(void);
extern int waitpid(int,int *,int);
extern int setsid(void);
extern void (*signal(int,void (*)(int)))(int);
extern void sync(void);
extern int execve(const char *,char *const[],char *const[]);
extern int puts(const char *);
extern void _exit(int);
extern void *CFDateCreate(void *,double);
extern double CFAbsoluteTimeGetCurrent(void);
extern void *CFStringCreateWithCString(void *,const char *,unsigned);
extern int IOPMSchedulePowerEvent(void *,void *,void *);
struct asset {const char *path;size_t length;unsigned char digest[32];};
#include "assets.h"
static int verify(void){
    char model[32]={0},build[32]={0};size_t ml=sizeof(model),bl=sizeof(build);
    if(sysctlbyname("hw.machine",model,&ml,0,0)||sysctlbyname("kern.osversion",build,&bl,0,0))return 1;
    if(strcmp(model,"iPad2,1")||strcmp(build,"13G36"))return 2;
    for(size_t i=0;i<sizeof(assets)/sizeof(assets[0]);i++){
        const struct asset *a=&assets[i];FILE *f=fopen(a->path,"rb");if(!f)return 3;
        void *p=malloc(a->length+1);if(!p){fclose(f);return 4;}
        size_t n=fread(p,1,a->length+1,f);fclose(f);
        unsigned char digest[32];CC_SHA256(p,n,digest);free(p);
        if(n!=a->length||memcmp(digest,a->digest,32))return 5;
    }
    return 0;
}
/* kloader takes over on the first wake after it puts the system to sleep, and
 * requests sleep again if a wake arrives early. Spaced RTC wakes replace the
 * Home press; Home still works if none of them lands. */
static int schedule_wakes(void){
    static const unsigned char after[]={12,18,25,35,50,70,100,140};
    void *type=CFStringCreateWithCString(0,"wake",0x08000100);
    void *id=CFStringCreateWithCString(0,"local.nerves.ipad2",0x08000100);
    double now=CFAbsoluteTimeGetCurrent();
    int scheduled=0;
    if(!type||!id)return 0;
    for(size_t i=0;i<sizeof(after);i++){
        void *when=CFDateCreate(0,now+after[i]);
        if(when&&!IOPMSchedulePowerEvent(when,id,type))scheduled++;
    }
    return scheduled;
}
int main(int argc,char **argv){
    if(argc!=2||(strcmp(argv[1],"check")&&strcmp(argv[1],"boot")))return 64;
    if(setgid(0)||setuid(0)||getuid()!=0)return 65;
    int err=verify();if(err){puts("Nerves boot files or device identity failed verification.");return 70+err;}
    if(!strcmp(argv[1],"check")){puts("Nerves boot files and device verified.");return 0;}
    int child=fork();if(child<0)return 66;if(child>0)return 0;
    if(setsid()<0)_exit(67);
    signal(1,(void (*)(int))1);signal(13,(void (*)(int))1);
    int log=open("/var/log/nerves-ipad2.log",0x0001|0x0008|0x0200,0600);
    int input=open("/dev/null",0);if(log<0||input<0)_exit(68);
    dup2(input,0);dup2(log,1);dup2(log,2);if(input>2)close(input);if(log>2)close(log);
    char *env[]={"PATH=/usr/bin:/bin:/usr/sbin:/sbin",0};
    puts(schedule_wakes()?"Wake timers scheduled.":"No wake timer scheduled; press Home after the screen goes dark.");
    /* The firmware learns the iPad's serial number from its environment. */
    char *serial[]={"/usr/local/nerves-ipad2/nerves-serial",0};
    int tool=fork();
    if(!tool){execve(serial[0],serial,env);_exit(127);}
    if(tool>0){int status;waitpid(tool,&status,0);}
    sync();sync();
    char *args[]={"/usr/local/nerves-ipad2/kloader","/usr/local/nerves-ipad2/iBEC.upgrade",0};
    execve(args[0],args,env);_exit(69);
}
