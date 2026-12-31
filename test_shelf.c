#include "src/search.c"
#include <archive.h>
#include <archive_entry.h>
#include <assert.h>
#include <unistd.h>
long long plat_free_space(const char *p){return 9000000000LL;}
long long plat_fat32_limit(void){return 4294967296LL;}
long long plat_space_reserve(void){return 1;}
void plat_fs_info(const char* p,long long*c,int*f){*c=4096;*f=0;}
int aeszip_is(){return 0;}
int aeszip_read(){abort();}
int rar_read(){abort();}
long long rar_unpacked_size(){abort();}
int main(void){
 char b[500000]={0}; FILE *f=fopen("../ru.html","rb");assert(f);fread(b,1,sizeof b-1,f);fclose(f);
 search_list *l=calloc(1,sizeof *l);assert(shelf_rows(b,l)==200&&l->n>10);
 printf("RuTor %d, size %lld, seeds %d\n",l->n,l->hits[0].size_bytes,l->hits[0].seeders);
 strcpy(l->hits[0].title,"[PS4] demo.fpkg");strcpy(l->hits[1].title,"PPSA12345.pkg");l->n=2;
 shelf_filter(l,"PS5 pkg","");assert(l->n==1&&strstr(l->hits[0].title,"PPSA"));free(l);
 char dir[]="/tmp/shelfXXXXXX";assert(mkdtemp(dir));assert(!chdir(dir));
 struct archive *a=archive_write_new();assert(!archive_write_set_format_7zip(a));assert(!archive_write_open_filename(a,"demo.7z"));
 struct archive_entry *e=archive_entry_new();archive_entry_set_pathname(e,"test/data.txt");archive_entry_set_size(e,5);archive_entry_set_filetype(e,AE_IFREG);archive_entry_set_perm(e,0644);
 assert(!archive_write_header(a,e));assert(archive_write_data(a,"shelf",5)==5);archive_entry_free(e);assert(!archive_write_close(a));archive_write_free(a);
 char key[600],err[1024]={0};assert(arc_kind("demo.7z",key,sizeof key));int rc=arc_unpack(dir,key,NULL,0,NULL,err,sizeof err);
 fprintf(stderr,"7z rc=%d %s\n",rc,err);assert(!rc);f=fopen("test/data.txt","rb");assert(f&&fread(b,1,5,f)==5&&!memcmp(b,"shelf",5));fclose(f);
 assert(!access("demo.7z",F_OK));unlink("demo.7z");unlink("test/data.txt");rmdir("test");chdir("/");rmdir(dir);
}
