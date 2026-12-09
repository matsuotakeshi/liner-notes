#define _POSIX_C_SOURCE 200809L
#include "display_resources.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

enum { MAX_UIS=16, MAX_CATALOG_BYTES=1024*1024, FIELD_COUNT=9 };

typedef struct {
    char *source;
    size_t length;
} DisplayResource;

struct DisplayResources {
    size_t ui_count, bytes;
    const char *uis[MAX_UIS];
    DisplayResource site[2][MAX_UIS+1][2][DISPLAY_SCREEN_COUNT];
};

static const char *const languages[]={"ja","en"};
static const char *const files[]={
    "banner.txt","welcome.txt","systemnews.txt","birthday.txt","goodbye.txt","sysinfo.txt","main.txt"
};

static int ui_name(const char *name) {
    size_t n=strlen(name);
    return n && n<=31 && strspn(name,"abcdefghijklmnopqrstuvwxyz0123456789-")==n;
}

static void fields(const DisplayContext *view,DisplayValue values[FIELD_COUNT]) {
    values[0]=(DisplayValue){"BBS_NAME",DISPLAY_TEXT,{.text="Liner Notes BBS"}};
    values[1]=(DisplayValue){"USER_NAME",DISPLAY_TEXT,{.text=view->user}};
    values[2]=(DisplayValue){"CONNECTION_NO",DISPLAY_NUMBER,{.number=view->connection}};
    values[3]=(DisplayValue){"IS_MEMBER",DISPLAY_FLAG,{.flag=view->member}};
    values[4]=(DisplayValue){"IS_ADMIN",DISPLAY_FLAG,{.flag=view->admin}};
    values[5]=(DisplayValue){"IS_SIGOP",DISPLAY_FLAG,{.flag=view->sigop}};
    values[6]=(DisplayValue){"HAS_MAIL",DISPLAY_FLAG,{.flag=view->mail}};
    values[7]=(DisplayValue){"HAS_CHAT",DISPLAY_FLAG,{.flag=view->chat}};
    values[8]=(DisplayValue){"HAS_VAULT",DISPLAY_FLAG,{.flag=view->vault}};
}

void display_resources_free(DisplayResources *catalog) {
    if(!catalog)return;
    for(size_t layer=0;layer<2;layer++)
        for(size_t ui=0;ui<=catalog->ui_count;ui++)
            for(size_t lang=0;lang<2;lang++)
                for(size_t screen=0;screen<DISPLAY_SCREEN_COUNT;screen++)
                    free(catalog->site[layer][ui][lang][screen].source);
    free(catalog);
}

static int resource_error(const char *root,const char *relative,unsigned line,const char *error) {
    fprintf(stderr,"display resources: %s/%s:%u: %s\n",root,relative,line,error);
    return 0;
}

static int valid_root(const char *root) {
#ifdef _WIN32
    DWORD attrs=GetFileAttributesA(root);
    return attrs!=INVALID_FILE_ATTRIBUTES && (attrs&FILE_ATTRIBUTE_DIRECTORY) &&
           !(attrs&FILE_ATTRIBUTE_REPARSE_POINT);
#else
    int fd=open(root,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if(fd<0)return 0;
    close(fd);
    return 1;
#endif
}

#ifdef _WIN32
static int read_resource(const char *root,const char *relative,char *bytes,size_t *size) {
    /* Windows is used for local tests too. Disallow traversal through junctions
     * or other reparse points, and rely on the administrator-controlled tree. */
    char path[4096];
    int n=snprintf(path,sizeof(path),"%s/%s",root,relative);
    if(n<0 || (size_t)n>=sizeof(path))return -1;
    for(char *p=path+strlen(root);;) {
        char old=*p;
        *p=0;
        DWORD attrs=GetFileAttributesA(path);
        *p=old;
        if(attrs==INVALID_FILE_ATTRIBUTES) {
            DWORD error=GetLastError();
            return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND?0:-1;
        }
        if((attrs&FILE_ATTRIBUTE_REPARSE_POINT) || !!(attrs&FILE_ATTRIBUTE_DIRECTORY)!=!!old)return -1;
        if(!old)break;
        char *next=strchr(p+1,'/');
        p=next?next:path+n;
    }
    FILE *input=fopen(path,"rb");
    if(!input)return -1;
    *size=fread(bytes,1,DISPLAY_SOURCE_MAX+1,input);
    int error=ferror(input);
    if(fclose(input))error=1;
    return error?-1:1;
}
#else
static int read_resource(const char *root,const char *relative,char *bytes,size_t *size) {
    int parent=open(root,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if(parent<0)return errno==ENOENT?0:-1;
    const char *p=relative;
    const char *slash;
    while((slash=strchr(p,'/'))) {
        char directory[32];
        size_t n=(size_t)(slash-p);
        if(n>=sizeof(directory)) { close(parent);return -1; }
        memcpy(directory,p,n);
        directory[n]=0;
        int child=openat(parent,directory,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
        int error=errno;
        close(parent);
        if(child<0)return error==ENOENT?0:-1;
        parent=child;
        p=slash+1;
    }
    int fd=openat(parent,p,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
    int error=errno;
    close(parent);
    if(fd<0)return error==ENOENT?0:-1;
    struct stat st;
    if(fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size>DISPLAY_SOURCE_MAX) {
        close(fd);return -1;
    }
    FILE *input=fdopen(fd,"rb");
    if(!input) { close(fd);return -1; }
    *size=fread(bytes,1,DISPLAY_SOURCE_MAX+1,input);
    error=ferror(input);
    if(fclose(input))error=1;
    return error?-1:1;
}
#endif

static int load_resource(DisplayResources *catalog,DisplayResource *item,const char *root,
                         const char *directory,const char *language,DisplayScreen screen) {
    char relative[128],bytes[DISPLAY_SOURCE_MAX+1];
    int n=snprintf(relative,sizeof(relative),"%s/%s/%s%s",directory,language,
                   screen==DISPLAY_MAIN_MENU?"menus/":"",files[screen]);
    if(n<0 || (size_t)n>=sizeof(relative))return 0;
    size_t length=0;
    int read=read_resource(root,relative,bytes,&length);
    if(read<0)return resource_error(root,relative,1,"unreadable, oversized or unsafe file");
    if(!read)return 1;
    DisplayValue schema[FIELD_COUNT];
    fields(&(DisplayContext){0},schema);
    DisplayError error;
    if(!display_template_validate(bytes,length,schema,FIELD_COUNT,&error))
        return resource_error(root,relative,error.line,error.message);
    if(length+1>MAX_CATALOG_BYTES-catalog->bytes)
        return resource_error(root,relative,1,"combined resource size limit exceeded");
    item->source=malloc(length+1);
    if(!item->source)return resource_error(root,relative,1,"could not allocate resource");
    memcpy(item->source,bytes,length);
    item->source[length]=0;
    item->length=length;
    catalog->bytes+=length+1;
    return 1;
}

int display_resources_load(DisplayResources **out,const char *standard,const char *local,
                           const char *const *uis,size_t ui_count) {
    if(ui_count>MAX_UIS)return 0;
    if(standard && !valid_root(standard))
        return resource_error(standard,".",1,"resource directory is missing or unsafe");
    if(local && !valid_root(local))
        return resource_error(local,".",1,"resource directory is missing or unsafe");
    for(size_t i=0;i<ui_count;i++)if(!ui_name(uis[i]))return 0;
    DisplayResources *next=calloc(1,sizeof(*next));
    if(!next)return 0;
    next->ui_count=ui_count;
    for(size_t i=0;i<ui_count;i++)next->uis[i]=uis[i];
    const char *roots[]={standard,local};
    for(size_t layer=0;layer<2;layer++) {
        if(!roots[layer])continue;
        for(size_t ui=0;ui<=ui_count;ui++) {
            char directory[40];
            if(ui==ui_count)strcpy(directory,"common");
            else snprintf(directory,sizeof(directory),"ui/%s",uis[ui]);
            for(size_t lang=0;lang<2;lang++)
                for(DisplayScreen s=0;s<DISPLAY_SCREEN_COUNT;s++)
                    if(!load_resource(next,&next->site[layer][ui][lang][s],roots[layer],
                                      directory,languages[lang],s)) {
                        display_resources_free(next);
                        return 0;
                    }
        }
    }
    display_resources_free(*out);
    *out=next;
    return 1;
}

int display_resources_render(const DisplayResources *catalog,DisplayScreen screen,
                             const DisplayContext *view,char *out,size_t capacity) {
    if(!catalog || screen<0 || screen>=DISPLAY_SCREEN_COUNT)return 0;
    size_t ui=0,common=catalog->ui_count;
    while(ui<common && strcmp(catalog->uis[ui],view->ui))ui++;
    size_t language=strcmp(view->language,"ja")!=0;
    for(;language<2;language++) {
        const DisplayResource *order[]={
            &catalog->site[1][ui][language][screen],&catalog->site[0][ui][language][screen],
            &catalog->site[1][common][language][screen],&catalog->site[0][common][language][screen]
        };
        for(size_t i=0;i<sizeof(order)/sizeof(*order);i++) {
            if(!order[i]->source)continue;
            DisplayValue values[FIELD_COUNT];
            fields(view,values);
            return display_template_render(order[i]->source,order[i]->length,values,FIELD_COUNT,
                                           view->caps,out,capacity,NULL);
        }
    }
    return 0;
}
