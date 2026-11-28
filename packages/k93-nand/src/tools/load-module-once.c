/* SPDX-License-Identifier: GPL-2.0-only
 * One finit_module syscall. No init_module fallback, decompression or retry.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
int main(int argc,char **argv)
{
 int fd,ret;struct stat st;
 if(argc<2||argc>3){fprintf(stderr,"Usage: load-module-once module.ko [parameters]\n");return 2;}
 fd=open(argv[1],O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
 if(fd<0){perror("open module");return 1;}
 if(fstat(fd,&st)||!S_ISREG(st.st_mode)){fprintf(stderr,"module must be a regular file\n");close(fd);return 1;}
 ret=syscall(SYS_finit_module,fd,argc==3?argv[2]:"",0);
 if(ret)perror("finit_module (not retried)");
 close(fd);return ret?1:0;
}
