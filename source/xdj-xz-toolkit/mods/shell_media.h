/* SPDX-License-Identifier: MIT */
#ifndef XZ_SHELL_MEDIA_H
#define XZ_SHELL_MEDIA_H
/* XDJ-XZ 1.26 worker-side media identity. Native USB1/USB2 routing remains
 * slots 0/1, taken from stock's own mount directory (/media/usb1, /media/usb2).
 * When xz_hub_depth admits a music_hubs=1 hub on the port opposite the loopback
 * cable, additional Rekordbox-formatted drives mounted under that port's directory
 * are enumerated into hub slots 2..XZ_SHMEDIA_SLOTS-1 with pinned slot stability. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>

#define XZ_SHMEDIA_PHYSICAL_SLOTS 2
#define XZ_SHMEDIA_HUB_SLOTS 4
#define XZ_SHMEDIA_SLOTS (XZ_SHMEDIA_PHYSICAL_SLOTS + XZ_SHMEDIA_HUB_SLOTS)

struct xz_shmedia {
 unsigned long mount_id;
 ino_t attachment_inode;
 dev_t attachment_device;
 ino_t root_inode;
 dev_t root_device;
 int probe_error;
 uint32_t generation; /* Filled atomically with this identity by the runtime worker probe. */
 char root[1024], database[1024], source[256];
 struct stat file;
 /* Device Library Plus beside it (PIONEER/rekordbox/exportLibrary.db and its -wal), "" when the stick has none. A stick
    with Plus and no export.pdb has database = plus. */
 char plus[1024];
 struct stat plus_file, plus_wal;
};
struct xz_shmedia_paths { const char *mountinfo, *media, *sysblock, *mounts; };
static const struct xz_shmedia_paths xz_shmedia_system={"/proc/self/mountinfo","/media","/sys/block","/proc/mounts"};
#define XZ_SHMEDIA_HUB_PARAMS_SYSTEM "/sys/module/xz_hub_depth/parameters"

static inline int xz_shmedia_same_file(const struct stat *a,const struct stat *b) {
 return a->st_dev==b->st_dev&&a->st_ino==b->st_ino&&a->st_size==b->st_size&&
        a->st_mtime==b->st_mtime&&a->st_ctime==b->st_ctime&&
        a->st_mtim.tv_nsec==b->st_mtim.tv_nsec&&a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
static inline int xz_shmedia_same_location(const struct xz_shmedia *a,const struct xz_shmedia *b) {
 return a->mount_id&&a->mount_id==b->mount_id&&a->root_inode==b->root_inode&&a->root_device==b->root_device&&
        !strcmp(a->root,b->root)&&!strcmp(a->source,b->source);
}
static inline int xz_shmedia_same_mount(const struct xz_shmedia *a,const struct xz_shmedia *b) {
 return xz_shmedia_same_location(a,b)&&a->attachment_inode==b->attachment_inode&&a->attachment_device==b->attachment_device;
}
static inline int xz_shmedia_same(const struct xz_shmedia *a,const struct xz_shmedia *b) {
 return xz_shmedia_same_mount(a,b)&&!strcmp(a->database,b->database)&&xz_shmedia_same_file(&a->file,&b->file)&&
        !strcmp(a->plus,b->plus)&&xz_shmedia_same_file(&a->plus_file,&b->plus_file)&&xz_shmedia_same_file(&a->plus_wal,&b->plus_wal);
}
/* The slot of a stock mount point: 0 for /media/usb1[/<name>], 1 for /media/usb2[/<name>], else -1.
 * Stock's udev rule (12-usb-memory-auto-mount.rules) picks usb1 or usb2 from the physical port (1-1* and
 * 2-1.2* are usb1, 2-1.1* is usb2, any hub, interface or partition below them included), mounts the
 * partition at /media/<slot>/<kernel name> and writes that path to /proc/udev_<slot>: the directory is the
 * slot stock itself shows the stick in and loads it from, so MODERN takes the same one. Mountinfo escapes
 * cannot denote supported device/mount paths. Reject instead of interpreting arbitrary whitespace, aliases,
 * submounts or traversal. */
static inline int xz_shmedia_slot_of(const char *point,const char *media) {
 size_t n=strlen(media);
 if(strncmp(point,media,n)||strncmp(point+n,"/usb",4)||
    (point[n+4]!='1'&&point[n+4]!='2'))return -1;
 int slot=point[n+4]-'1';
 const char *s=point+n+5;
 if(!*s)return slot;
 if(*s++!='/'||!*s)return -1;
 for(;*s;s++)if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||*s=='_'||*s=='-'))return -1;
 return slot;
}
/* The mounted partition's block device as attached now (its sysfs node), for the stale-mount guard below:
 * a pulled stick's node is gone even while a FUSE mount of it is still listed. Neither its removable flag
 * (portable SSDs and many USB 3 sticks report fixed) nor its port path (hubs, card readers, interface 1,
 * the other controller) decides anything: stock's rule already put the mount in its slot. */
static inline int xz_shmedia_attachment(const struct xz_shmedia_paths *paths,const char *source,struct stat *identity) {
 if(strncmp(source,"/dev/sd",7))return 0;
 const char *s=source+7;while(*s>='a'&&*s<='z')s++;
 if(s==source+7)return 0;
 const char *partition=s;while(*s>='0'&&*s<='9')s++;
 if(*s)return 0;
 char disk[64],node[2048],resolved[4096];size_t n=(size_t)(partition-(source+5));
 if(n>=sizeof disk)return 0;
 memcpy(disk,source+5,n);disk[n]=0;
 int length=s==partition?snprintf(node,sizeof node,"%s/%s",paths->sysblock,disk):
                         snprintf(node,sizeof node,"%s/%s/%s",paths->sysblock,disk,source+5);
 if(length<0||length>=(int)sizeof node)return 0;
 if(!realpath(node,resolved)||stat(resolved,identity))return 0;
 return 1;
}
/* Stock's library check (UsbMountManager::hasDbFile, firmware 1.26): either folder, PIONEER first. */
static const char *const xz_shmedia_export_paths[2]={"/PIONEER/rekordbox/export.pdb","/.PIONEER/rekordbox/export.pdb"};
/* rekordbox's Device Library Plus, which stock 1.26 does not read: MODERN lists it beside export.pdb, or alone. */
static const char *const xz_shmedia_plus_paths[2]={"/PIONEER/rekordbox/exportLibrary.db","/.PIONEER/rekordbox/exportLibrary.db"};
/* A mounted partition of the requested slot, with its export when need_export. No directory scan, no
 * unreadable-proc trust. */
static inline int xz_shmedia_candidate(const struct xz_shmedia_paths *paths,int slot,unsigned long id,
                                const char *point,const char *device,struct xz_shmedia *out,int need_export) {
 if(xz_shmedia_slot_of(point,paths->media)!=slot||strlen(device)>=sizeof out->source)return 0;
 struct stat attachment,root,file;
 if(!xz_shmedia_attachment(paths,device,&attachment)||lstat(point,&root)||!S_ISDIR(root.st_mode))return 0;
 struct xz_shmedia candidate;memset(&candidate,0,sizeof candidate);
 int have=0;
 for(int k=0;k<2&&!have;k++){
  if(snprintf(candidate.database,sizeof candidate.database,"%s%s",point,xz_shmedia_export_paths[k])>=(int)sizeof candidate.database)return 0;
  have=!lstat(candidate.database,&file)&&S_ISREG(file.st_mode)&&file.st_dev==root.st_dev;
 }
 /* Device Library Plus: beside the export (the same folder first), or the stick's only library. */
 struct stat plus,wal;int have_plus=0;
 memset(&plus,0,sizeof plus);memset(&wal,0,sizeof wal);
 for(int k=0;k<2&&!have_plus&&need_export;k++){
  if(snprintf(candidate.plus,sizeof candidate.plus,"%s%s",point,xz_shmedia_plus_paths[k])>=(int)sizeof candidate.plus-4)return 0;
  have_plus=!lstat(candidate.plus,&plus)&&S_ISREG(plus.st_mode)&&plus.st_dev==root.st_dev;
 }
 if(have_plus){
  char wal_path[sizeof candidate.plus+8];snprintf(wal_path,sizeof wal_path,"%s-wal",candidate.plus);
  if(lstat(wal_path,&wal)||!S_ISREG(wal.st_mode)||wal.st_dev!=root.st_dev)memset(&wal,0,sizeof wal);
  if(!have){snprintf(candidate.database,sizeof candidate.database,"%s",candidate.plus);file=plus;have=1;}
 }else{candidate.plus[0]=0;memset(&plus,0,sizeof plus);}
 if(need_export&&!have)return 0;
 if(!need_export){memset(&file,0,sizeof file);candidate.database[0]=0;candidate.plus[0]=0;memset(&plus,0,sizeof plus);memset(&wal,0,sizeof wal);}
 candidate.plus_file=plus;candidate.plus_wal=wal;
 candidate.mount_id=id;candidate.attachment_inode=attachment.st_ino;candidate.attachment_device=attachment.st_dev;
 candidate.root_inode=root.st_ino;candidate.root_device=root.st_dev;
 snprintf(candidate.root,sizeof candidate.root,"%s",point);
 snprintf(candidate.source,sizeof candidate.source,"%s",device);candidate.file=file;
 *out=candidate;return 1;
}
static inline int xz_shmedia_discover_any(const struct xz_shmedia_paths *paths,int slot,struct xz_shmedia *out,int need_export) {
 memset(out,0,sizeof *out);if(slot<0||slot>1)return 0;
 /* Some qualified XZ kernels expose empty mountinfo. /proc/mounts is the
  * proven fallback; neither directory presence nor an unreadable table grants
  * presence. Root+attachment identities replace the unavailable mount ID. */
 for(int fallback=0;fallback<2;fallback++){
  const char *input=fallback?paths->mounts:paths->mountinfo;
  FILE *f=input?fopen(input,"r"):NULL;if(!f)continue;
  /* Several partitions or cards on one slot: the first mounted that qualifies, as stock's PathDecider takes
     the first partition of the slot holding a library (else the first partition). Mount order is the
     order stock's rule mounted and announced them. */
  char line[4096];int found=0,records=0;
  while(fgets(line,sizeof line,f)) {
   char *fields[64],*save=NULL;int count=0,sep=-1;
   for(char *s=strtok_r(line," \n",&save);s&&count<64;s=strtok_r(NULL," \n",&save)){
    fields[count]=s;if(!strcmp(s,"-"))sep=count;count++;
   }
   const char *device,*point;unsigned long id=1;
   if(fallback){if(count<4)continue;device=fields[0];point=fields[1];}
   else{
    if(count<10||sep<6||sep+3>=count)continue;
    char *end=NULL;id=strtoul(fields[0],&end,10);if(!id||!end||*end)continue;
    if(strcmp(fields[3],"/"))continue;
    device=fields[sep+2];point=fields[4];
   }
   records++;
   if(found)continue; /* keep reading: a read error later in the table still voids it */
   struct xz_shmedia candidate;
   if(!xz_shmedia_candidate(paths,slot,id,point,device,&candidate,need_export))continue;
   *out=candidate;found=1;
  }
  int failed=ferror(f);fclose(f);
  if(!failed&&records){
   if(!found){memset(out,0,sizeof *out);return 0;}
   return 1;
  }
  memset(out,0,sizeof *out);
 }
 out->probe_error=1;return 0;
}
static inline int xz_shmedia_discover(const struct xz_shmedia_paths *paths,int slot,struct xz_shmedia *out) {
 return xz_shmedia_discover_any(paths,slot,out,1);
}
/* A stick mounted on the slot whatever it holds: 1 when any partition of the slot is mounted (the mods' own
 * stick has two). A stick without a rekordbox export (folders only) is one stock browses by folder and MODERN
 * cannot list. */
static inline int xz_shmedia_mounted(const struct xz_shmedia_paths *paths,int slot) {
 struct xz_shmedia any;return xz_shmedia_discover_any(paths,slot,&any,0);
}
struct xz_shmedia_guard { struct xz_shmedia bound; };
/* A stick mounted on the slot with no rekordbox library (database and plus ""): the partition stock's PathDecider takes
 * when none of the slot's partitions holds a library, the first mounted (MODERN lists it by folder).
 * The same stale-mount guard as xz_shmedia_refresh. */
static inline int xz_shmedia_refresh_folders(const struct xz_shmedia_paths *paths,int slot,
                                      struct xz_shmedia_guard *guard,struct xz_shmedia *out) {
 if(!xz_shmedia_discover_any(paths,slot,out,0)){
  if(!out->probe_error)memset(&guard->bound,0,sizeof guard->bound);
  return 0;
 }
 if(xz_shmedia_same_location(&guard->bound,out)&&!xz_shmedia_same_mount(&guard->bound,out)){
  memset(out,0,sizeof *out);out->probe_error=2;return 0;
 }
 guard->bound=*out;return 1;
}
/* 1: the media is a stick listed by folder (no library file). */
static inline int xz_shmedia_by_folder(const struct xz_shmedia *m) { return m&&m->mount_id&&!m->database[0]; }
/* Serialised by the worker-side caller. A stale fuse mount must not be rebound
 * to a new attachment merely because /dev/sdX was reused. Require a different
 * mounted-root identity or an observed absence before admitting that binding.
 * An unreadable table is not evidence of absence and cannot clear quarantine. */
static inline int xz_shmedia_refresh(const struct xz_shmedia_paths *paths,int slot,
                              struct xz_shmedia_guard *guard,struct xz_shmedia *out) {
 if(!xz_shmedia_discover(paths,slot,out)){
  if(!out->probe_error)memset(&guard->bound,0,sizeof guard->bound);
  return 0;
 }
 if(xz_shmedia_same_location(&guard->bound,out)&&!xz_shmedia_same_mount(&guard->bound,out)){
  memset(out,0,sizeof *out);out->probe_error=2;return 0;
 }
 guard->bound=*out;return 1;
}

/* ---- Multi-drive USB hub support (music_hubs=1) ---- */
static inline int xz_shmedia_valid_name(const char *s,size_t len) {
 if(!s||!len)return 0;
 for(size_t i=0;i<len;i++){
  char c=s[i];
  if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return 0;
 }
 return 1;
}
/* Parent block disk name of /dev/sd[a-z]+[0-9]* (e.g. "/dev/sda2" -> "sda"), for deduplicating
 * multi-partition drives while allowing distinct drives behind a USB hub. */
static inline int xz_shmedia_disk_of(const char *source,char *disk,size_t cap) {
 if(!source||!disk||!cap||strncmp(source,"/dev/sd",7))return 0;
 const char *s=source+7;while(*s>='a'&&*s<='z')s++;
 if(s==source+7)return 0;
 const char *p=s;while(*p>='0'&&*p<='9')p++;
 if(*p)return 0;
 size_t n=(size_t)(s-(source+5));
 if(!n||n>=cap)return 0;
 memcpy(disk,source+5,n);disk[n]=0;
 return 1;
}
/* Safe leaf mount name of "<media>/usb[12]/<name>" (e.g. "/media/usb1/sdb1" -> "sdb1"). */
static inline int xz_shmedia_mount_name(const char *point,char *out,size_t cap) {
 if(!point||!out||!cap)return 0;
 const char *slash=strrchr(point,'/');
 if(!slash||!slash[1])return 0;
 size_t n=strlen(slash+1);
 if(n>=cap||!xz_shmedia_valid_name(slash+1,n))return 0;
 memcpy(out,slash+1,n+1);
 return 1;
}
/* Safely normalizes "/media/usb[12]/<name1>/../<name2>/<rest>" -> "/media/usb[12]/<name2>/<rest>".
 * Any other ".." traversal is rejected. Already-normalized paths are copied unchanged. Returns 0 on success. */
static inline int xz_shmedia_normalize_usb_path(const char *path,char *out,size_t cap) {
 if(!path||path[0]!='/'||!out||!cap||strchr(path,'\\'))return -1;
 static const char prefix[]="/media/usb";
 const size_t plen=sizeof prefix-1;
 if(!strncmp(path,prefix,plen)&&(path[plen]=='1'||path[plen]=='2')&&path[plen+1]=='/'){
  const char *n1=path+plen+2;
  const char *s1=strchr(n1,'/');
  if(s1&&xz_shmedia_valid_name(n1,(size_t)(s1-n1))&&!strncmp(s1,"/../",4)){
   const char *n2=s1+4;
   const char *s2=strchr(n2,'/');
   size_t n2len=s2?(size_t)(s2-n2):strlen(n2);
   const char *rest=s2?s2:"";
   if(xz_shmedia_valid_name(n2,n2len)&&!strstr(rest,"/../")){
    size_t rlen=strlen(rest);
    if(rlen>=3&&!strcmp(rest+rlen-3,"/.."))return -1;
    int wrote=snprintf(out,cap,"/media/usb%c/%.*s%s",path[plen],(int)n2len,n2,rest);
    return wrote>0&&(size_t)wrote<cap?0:-1;
   }
   return -1;
  }
 }
 if(strstr(path,"/../"))return -1;
 size_t len=strlen(path);
 if(len>=3&&!strcmp(path+len-3,"/.."))return -1;
 if(len>=cap)return -1;
 memcpy(out,path,len+1);
 return 0;
}
static inline int xz_shmedia_read_param(const char *dir,const char *name,char *out,size_t cap) {
 if(!dir||!dir[0]||!name||!out||cap<2)return 0;
 char path[2048];
 int len=snprintf(path,sizeof path,"%s/%s",dir,name);
 if(len<0||len>=(int)sizeof path)return 0;
 FILE *f=fopen(path,"r");if(!f)return 0;
 char *got=fgets(out,(int)cap,f);
 fclose(f);
 if(!got)return 0;
 size_t n=strlen(out);
 while(n&&(out[n-1]=='\n'||out[n-1]=='\r'||out[n-1]==' '||out[n-1]=='\t'))out[--n]=0;
 return n>0;
}
static inline int xz_shmedia_param_truthy(const char *s) {
 return s&&((s[0]=='Y'||s[0]=='y'||s[0]=='1')&&s[1]==0);
}
static inline int xz_shmedia_param_uint(const char *s,unsigned long *out) {
 if(!s||!s[0]||s[0]<'0'||s[0]>'9')return 0;
 char *end=NULL;unsigned long v=strtoul(s,&end,10);
 if(!end||*end)return 0;
 *out=v;return 1;
}
/* Physical USB slot (0 = USB1, 1 = USB2) that currently holds an admitted music_hubs=1 hub
 * according to xz_hub_depth's sysfs parameters, or -1 when no music hub is admitted. */
static inline int xz_shmedia_hub_port(const char *hub_params) {
 if(!hub_params||!hub_params[0])return -1;
 char apply[16],music[16],loop[16],devnum[32];
 if(!xz_shmedia_read_param(hub_params,"apply",apply,sizeof apply)||!xz_shmedia_param_truthy(apply))return -1;
 if(!xz_shmedia_read_param(hub_params,"music_hubs",music,sizeof music)||!xz_shmedia_param_truthy(music))return -1;
 unsigned long lp=0,dn=0;
 if(!xz_shmedia_read_param(hub_params,"loopback_port",loop,sizeof loop)||!xz_shmedia_param_uint(loop,&lp))return -1;
 if(lp!=1ul&&lp!=2ul)return -1;
 if(!xz_shmedia_read_param(hub_params,"music_hub_devnum",devnum,sizeof devnum)||!xz_shmedia_param_uint(devnum,&dn)||!dn)return -1;
 return lp==2ul?0:1; /* opposite top port */
}
typedef int (*xz_shmedia_hidden_fn)(const char *point,unsigned long mount_id,unsigned long long dev,void *ctx);
/* Enumerates up to cap distinct-disk qualifying mounts on physical_slot (0 = USB1, 1 = USB2) in mount order.
 * Multiple partitions of the same parent block disk collapse to the first qualifying partition, matching stock. */
static inline int xz_shmedia_enumerate(const struct xz_shmedia_paths *paths,int physical_slot,
                                       struct xz_shmedia *out,int cap,int need_export,
                                       xz_shmedia_hidden_fn is_hidden,void *hidden_ctx,int *probe_error) {
 if(probe_error)*probe_error=0;
 if(!paths||!out||cap<=0||physical_slot<0||physical_slot>1)return 0;
 if(cap>XZ_SHMEDIA_SLOTS)cap=XZ_SHMEDIA_SLOTS;
 for(int fallback=0;fallback<2;fallback++){
  const char *input=fallback?paths->mounts:paths->mountinfo;
  FILE *f=input?fopen(input,"r"):NULL;if(!f)continue;
  char line[4096],disks[XZ_SHMEDIA_SLOTS][64];
  int found=0,records=0;
  while(fgets(line,sizeof line,f)){
   char *fields[64],*save=NULL;int count=0,sep=-1;
   for(char *s=strtok_r(line," \n",&save);s&&count<64;s=strtok_r(NULL," \n",&save)){
    fields[count]=s;if(!strcmp(s,"-"))sep=count;count++;
   }
   const char *device,*point;unsigned long id=1;
   if(fallback){if(count<4)continue;device=fields[0];point=fields[1];}
   else{
    if(count<10||sep<6||sep+3>=count)continue;
    char *end=NULL;id=strtoul(fields[0],&end,10);if(!id||!end||*end)continue;
    if(strcmp(fields[3],"/"))continue;
    device=fields[sep+2];point=fields[4];
   }
   records++;
   if(found>=cap)continue; /* keep reading: a read error later in the table still voids it */
   struct xz_shmedia candidate;
   if(!xz_shmedia_candidate(paths,physical_slot,id,point,device,&candidate,need_export))continue;
   if(is_hidden&&is_hidden(candidate.root,candidate.mount_id,(unsigned long long)candidate.root_device,hidden_ctx))continue;
   char disk[64];
   if(!xz_shmedia_disk_of(candidate.source,disk,sizeof disk))continue;
   int dup=0;
   for(int k=0;k<found;k++)if(!strcmp(disks[k],disk)){dup=1;break;}
   if(dup)continue;
   snprintf(disks[found],sizeof disks[found],"%s",disk);
   out[found++]=candidate;
  }
  int failed=ferror(f);fclose(f);
  if(!failed&&records)return found;
  memset(out,0,(size_t)cap*sizeof *out);
 }
 if(probe_error)*probe_error=1;
 return 0;
}
struct xz_shmedia_slot_state {
 struct xz_shmedia_guard guard;
 struct xz_shmedia media;
 int active;
 int physical_slot; /* 0 = USB1, 1 = USB2 */
};
struct xz_shmedia_table {
 struct xz_shmedia_slot_state slot[XZ_SHMEDIA_SLOTS];
 int hub_port; /* -1 none, 0 USB1, 1 USB2 */
};
/* Transfers any bound identity matching cand's mount location from hub slots on port p to slot[p]
 * before hub slots are retired, so stale-mount quarantine is never lost across hub->single or export->folder transitions. */
static inline void xz_shmedia_port_transfer_guard(struct xz_shmedia_table *table,int p,const struct xz_shmedia *cand) {
 if(table->slot[p].guard.bound.mount_id&&xz_shmedia_same_location(&table->slot[p].guard.bound,cand))return;
 for(int s=XZ_SHMEDIA_PHYSICAL_SLOTS;s<XZ_SHMEDIA_SLOTS;s++){
  if(table->slot[s].physical_slot==p&&table->slot[s].guard.bound.mount_id&&
     xz_shmedia_same_location(&table->slot[s].guard.bound,cand)){
   table->slot[p].guard.bound=table->slot[s].guard.bound;
   return;
  }
 }
}
/* Refreshes primary slots 0..1 and (when music_hubs=1 is admitted) hub slots 2..XZ_SHMEDIA_SLOTS-1.
 * Pinned slot stability: a mounted drive keeps its slot across siblings being plugged/unplugged.
 * Stale-mount quarantine: a recycled attachment at the same location is refused (probe_error=2) until
 * observed absent; an unreadable mount table never clears quarantine. */
static inline void xz_shmedia_table_refresh(const struct xz_shmedia_paths *paths,const char *hub_params,
                                            struct xz_shmedia_table *table,
                                            xz_shmedia_hidden_fn is_hidden,void *hidden_ctx) {
 if(!paths||!table)return;
 int hub_port=xz_shmedia_hub_port(hub_params);
 table->hub_port=hub_port;
 for(int p=0;p<XZ_SHMEDIA_PHYSICAL_SLOTS;p++){
  table->slot[p].physical_slot=p;
  if(p!=hub_port){
   struct xz_shmedia cand;int err=0;
   int n=xz_shmedia_enumerate(paths,p,&cand,1,1,is_hidden,hidden_ctx,&err);
   if(!n&&!err)n=xz_shmedia_enumerate(paths,p,&cand,1,0,is_hidden,hidden_ctx,&err);
   if(err){
    for(int s=0;s<XZ_SHMEDIA_SLOTS;s++){
     if(s!=p&&(s<XZ_SHMEDIA_PHYSICAL_SLOTS||table->slot[s].physical_slot!=p))continue;
     memset(&table->slot[s].media,0,sizeof table->slot[s].media);
     table->slot[s].active=0;table->slot[s].media.probe_error=1;
    }
    continue;
   }
   if(n)xz_shmedia_port_transfer_guard(table,p,&cand);
   /* Clear any hub slots that previously belonged to this physical port once the table was read cleanly. */
   for(int s=XZ_SHMEDIA_PHYSICAL_SLOTS;s<XZ_SHMEDIA_SLOTS;s++){
    if(table->slot[s].physical_slot==p&&(table->slot[s].active||table->slot[s].guard.bound.mount_id)){
     memset(&table->slot[s],0,sizeof table->slot[s]);
    }
   }
   if(!n){
    memset(&table->slot[p].media,0,sizeof table->slot[p].media);
    table->slot[p].active=0;
    table->slot[p].media.probe_error=0;
    memset(&table->slot[p].guard.bound,0,sizeof table->slot[p].guard.bound);
   }else if(xz_shmedia_same_location(&table->slot[p].guard.bound,&cand)&&
            !xz_shmedia_same_mount(&table->slot[p].guard.bound,&cand)){
    memset(&table->slot[p].media,0,sizeof table->slot[p].media);
    table->slot[p].active=0;table->slot[p].media.probe_error=2;
   }else{
    table->slot[p].guard.bound=cand;table->slot[p].media=cand;table->slot[p].active=1;
   }
   continue;
  }
  /* Admitted music_hubs=1 port: enumerate all distinct-disk Rekordbox drives on this port. */
  struct xz_shmedia cands[XZ_SHMEDIA_SLOTS];int err=0;
  int n=xz_shmedia_enumerate(paths,p,cands,XZ_SHMEDIA_SLOTS,1,is_hidden,hidden_ctx,&err);
  if(err){
   for(int s=0;s<XZ_SHMEDIA_SLOTS;s++){
    if(s!=p&&(s<XZ_SHMEDIA_PHYSICAL_SLOTS||table->slot[s].physical_slot!=p))continue;
    memset(&table->slot[s].media,0,sizeof table->slot[s].media);
    table->slot[s].active=0;table->slot[s].media.probe_error=1;
   }
   continue;
  }
  if(!n){
   /* No Rekordbox export on the hub port: check folders-only fallback before retiring hub-slot guards. */
   struct xz_shmedia folder_cand;
   int fn=xz_shmedia_enumerate(paths,p,&folder_cand,1,0,is_hidden,hidden_ctx,&err);
   if(err){
    for(int s=0;s<XZ_SHMEDIA_SLOTS;s++){
     if(s!=p&&(s<XZ_SHMEDIA_PHYSICAL_SLOTS||table->slot[s].physical_slot!=p))continue;
     memset(&table->slot[s].media,0,sizeof table->slot[s].media);
     table->slot[s].active=0;table->slot[s].media.probe_error=1;
    }
    continue;
   }
   if(fn)xz_shmedia_port_transfer_guard(table,p,&folder_cand);
   for(int s=XZ_SHMEDIA_PHYSICAL_SLOTS;s<XZ_SHMEDIA_SLOTS;s++){
    if(table->slot[s].physical_slot==p)memset(&table->slot[s],0,sizeof table->slot[s]);
   }
   if(!fn){
    memset(&table->slot[p].media,0,sizeof table->slot[p].media);
    table->slot[p].active=0;table->slot[p].media.probe_error=0;
    memset(&table->slot[p].guard.bound,0,sizeof table->slot[p].guard.bound);
   }else if(xz_shmedia_same_location(&table->slot[p].guard.bound,&folder_cand)&&
            !xz_shmedia_same_mount(&table->slot[p].guard.bound,&folder_cand)){
    memset(&table->slot[p].media,0,sizeof table->slot[p].media);
    table->slot[p].active=0;table->slot[p].media.probe_error=2;
   }else{
    table->slot[p].guard.bound=folder_cand;table->slot[p].media=folder_cand;table->slot[p].active=1;
   }
   continue;
  }
  int used[XZ_SHMEDIA_SLOTS];memset(used,0,sizeof used);
  /* Pass 1: preserve existing pinned mounts (primary slot p and hub slots 2..XZ_SHMEDIA_SLOTS-1). */
  for(int s=0;s<XZ_SHMEDIA_SLOTS;s++){
   if(s!=p&&(s<XZ_SHMEDIA_PHYSICAL_SLOTS||table->slot[s].physical_slot!=p))continue;
   if(!table->slot[s].guard.bound.mount_id)continue;
   int matched=-1;
   for(int c=0;c<n;c++){
    if(used[c])continue;
    if(xz_shmedia_same_location(&table->slot[s].guard.bound,&cands[c])){matched=c;break;}
   }
   if(matched<0){
    memset(&table->slot[s].media,0,sizeof table->slot[s].media);
    memset(&table->slot[s].guard.bound,0,sizeof table->slot[s].guard.bound);
    table->slot[s].active=0;
   }else if(!xz_shmedia_same_mount(&table->slot[s].guard.bound,&cands[matched])){
    used[matched]=1;
    memset(&table->slot[s].media,0,sizeof table->slot[s].media);
    table->slot[s].active=0;table->slot[s].media.probe_error=2;
   }else{
    used[matched]=1;
    table->slot[s].guard.bound=cands[matched];
    table->slot[s].media=cands[matched];
    table->slot[s].active=1;
    table->slot[s].physical_slot=p;
   }
  }
  /* Pass 2: assign newly attached drives to primary slot p if free, else lowest free hub slot. */
  for(int c=0;c<n;c++){
   if(used[c])continue;
   int dst=-1;
   if(!table->slot[p].active&&!table->slot[p].guard.bound.mount_id)dst=p;
   else{
    for(int s=XZ_SHMEDIA_PHYSICAL_SLOTS;s<XZ_SHMEDIA_SLOTS;s++){
     if(!table->slot[s].active&&!table->slot[s].guard.bound.mount_id){dst=s;break;}
    }
   }
   if(dst<0)break;
   table->slot[dst].guard.bound=cands[c];
   table->slot[dst].media=cands[c];
   table->slot[dst].active=1;
   table->slot[dst].physical_slot=p;
  }
 }
}
#endif
