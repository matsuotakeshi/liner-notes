#include "session_wwiv.h"
#include "session_display.h"
#include "mmm_input.h"
#include "vault_commands.h"
#include <stdio.h>

static int binary_available(const Session *s) {
    return s->connection.binary_allowed && s->connection.zmodem_available;
}

void wwiv_pds_menu(Session *s) {
    const WwivUi *u=wwiv_view(s);
    if(u->pds_batch) {
        if(session_display_emit(s,DISPLAY_FILE_BATCH_MENU))return;
        session_menu_heading(s,"WWIV | Batch transfer","WWIV | バッチ転送");
        SESSION_MENU_ITEMS(s,2,{"A ID","Queue a file","対象追加"},{"D ID","Remove a file","対象除外"},
            {"L","Queue and total bytes","対象と合計サイズ"},{"C","Clear queue","対象を消去"},
            {"Q","Return to PDS","PDSへ戻る"});
        if(binary_available(s))SESSION_MENU_ITEMS(s,2,{"Y","Start batch","一括転送開始"},
            {"O","Transfer then disconnect","一括転送後に切断"},{"PROTOCOL name","Transfer protocol","転送方式"});
        return;
    }
    if(mmm_display_submenu(s,DISPLAY_FILES_MENU,NULL))return;
    session_menu_heading(s,"WWIV / Liner Notes  [PDS]","WWIV / Liner Notes  [PDS]");
    SESSION_MENU_ITEMS(s,2,{"* / ID","List / select directory","ディレクトリ一覧／選択"},
        {"L","List files","ファイル一覧"},{"B ID","File information","ファイル情報"},
        {"S name","Search filenames","ファイル名検索"},{"F text","Search descriptions","説明文検索"},
        {"N","New files","新着ファイル"},{"P [date]","New-file date","新着ファイル基準日"},
        {"X","Batch queue","バッチ待ち行列"},{"MORE","Next page","次ページ"},
        {"?","Help","ヘルプ"},{"Q","Return to BBS","BBSへ戻る"});
    if(binary_available(s))SESSION_MENU_ITEMS(s,2,{"D [ID]","Download","ダウンロード"},
        {"U [description]","Upload","アップロード"},{"RESUME","Resume ZMODEM upload","ZMODEM登録を再開"});
    if(s->core.admin || s->core.sigop)SESSION_MENU_ITEMS(s,1,{"R ID","Delete file (authorized boards)","ファイル削除（権限がある領域）"});
    mmm_extensions_hint(s);
}

static void list_dirs(Session *s,uint32_t cursor,uint32_t base) {
    WwivUi *u=wwiv_state(s);
    OperationRequest *q=mmm_request(s,'Y');
    if(q) {
        q->action=VAULT_CMD_BOARDS;q->number=cursor;
        if(mmm_submit(s,q,JOB_FILES)) {
            u->dir_base=base;u->dir_count=0;u->dir_next=0;u->file_next_is_dirs=1;
        }
    }
}

static void enter_dir(Session *s,uint32_t number) {
    WwivUi *u=wwiv_state(s);
    if(number<=u->dir_base || number-u->dir_base>u->dir_count) { mmm_bad_service_command(s);return; }
    unsigned row=number-u->dir_base-1;
    mmm_file_enter(s,u->dirs[row]);
    if(s->core.pending) {
        u->dir_pending=number;
        strcpy(u->pending_label,u->labels[row]);
    }
}

static void files_page(Session *s,uint32_t cursor) {
    WwivUi *u=wwiv_state(s);MmmUi *m=&u->common;
    const char *path=*m->file_path?m->file_path:"-";
    OperationRequest *q=mmm_request(s,'Y');
    if(!q)return;
    q->action=m->file_action;q->number=cursor;
    switch(m->file_action) {
    case VAULT_CMD_NEWS:
        snprintf(q->body,sizeof(q->body),"%s|@%llu:18446744073709551615",
                 path,(unsigned long long)u->file_since);break;
    case VAULT_CMD_SEARCH_NAME:case VAULT_CMD_SEARCH_DESCRIPTION:
        snprintf(q->body,sizeof(q->body),"%s|%s",path,m->file_filter);break;
    default:strcpy(q->title,path);break;
    }
    if(mmm_submit(s,q,JOB_FILES)) { u->file_next=0;u->file_next_is_dirs=0; }
}

static void protocol_menu(Session *s,int upload) {
    WwivUi *u=wwiv_state(s);
    if(!binary_available(s)) { mmm_bad_service_command(s);return; }
    u->file_upload=upload;u->question=WWIV_PROTOCOL;
    SESSION_MENU_ITEMS(s,2,{"X","XMODEM (CRC)","XMODEM (CRC)"},{"Y","YMODEM","YMODEM"},
        {"Z","ZMODEM","ZMODEM"},{"G","YMODEM-G","YMODEM-G"},{"Q","Cancel","取消"});
    if(upload)mmm_say(s,"For XMODEM enter X filename|bytes.\r\n","XMODEMは X ファイル名|バイト数 を入力します。\r\n");
}

static void protocol_answer(Session *s,WwivCommand c) {
    WwivUi *u=wwiv_state(s);
    const char *protocol=wwiv_key(c,"X")?"xmodem":wwiv_key(c,"Y")?"ymodem":
        wwiv_key(c,"Z")?"zmodem":wwiv_key(c,"G")?"ymodem-g":NULL;
    if(wwiv_key(c,"Q"))return;
    if(!protocol || (*c.argument && (!u->file_upload || !wwiv_key(c,"X")))) {
        mmm_bad_service_command(s);return;
    }
    mmm_ui_transfer_protocol(s,protocol);
    if(!u->file_upload)mmm_ui_transfer(s,0,u->target_id,"",0);
    else {
        char upload[241];
        if(wwiv_key(c,"X")) {
            const char *split=strchr(c.argument,'|');
            uint32_t bytes;
            if(!split || split==c.argument || !mmm_number(split+1,&bytes) ||
               strlen(c.argument)+strlen(u->upload_text)+1>=sizeof(upload)) {
                mmm_bad_service_command(s);return;
            }
            size_t length=strlen(c.argument),desc=strlen(u->upload_text);
            memcpy(upload,c.argument,length);
            upload[length]='|';
            memcpy(upload+length+1,u->upload_text,desc+1);
        } else strcpy(upload,u->upload_text);
        if(!mmm_ui_filer_command(s,"put",upload))mmm_bad_service_command(s);
    }
}

static void file_detail(Session *s,uint32_t id,int download) {
    WwivUi *u=wwiv_state(s);
    if(download)u->target_id=id;
    mmm_simple_operation(s,'Y',VAULT_CMD_INFO,id,JOB_FILES);
    if(download && s->core.pending)u->question=WWIV_PROTOCOL;
}

static void batch_list(Session *s) {
    const WwivUi *u=wwiv_view(s);
    const BatchSelection *b=&u->common.files;
    uint64_t bytes=0;
    for(unsigned i=0;i<b->count;i++) {
        char line[90];snprintf(line,sizeof(line),"#%u  %u B  %s\r\n",b->ids[i],u->file_sizes[i],
            b->done[i]?mmm_local(s,"done","完了"):mmm_local(s,"pending","未転送"));
        session_menu_wrap(s,line);bytes+=u->file_sizes[i];
    }
    char total[105];snprintf(total,sizeof(total),mmm_local(s,"%u selected, %llu bytes\r\n","選択 %u 件、合計 %llu バイト\r\n"),
                             b->count,(unsigned long long)bytes);
    session_menu_wrap(s,total);
}

static void batch_command(Session *s,WwivCommand c) {
    WwivUi *u=wwiv_state(s);BatchSelection *b=&u->common.files;uint32_t id;
    if(wwiv_key(c,"Q")) { u->pds_batch=0;wwiv_pds_menu(s); }
    else if(wwiv_key(c,"A") && mmm_number(c.argument,&id))mmm_ui_filer_command(s,"add",c.argument);
    else if(wwiv_key(c,"D") && mmm_number(c.argument,&id)) {
        for(unsigned i=0;i<b->count;i++)if(b->ids[i]==id) {
            memmove(u->file_sizes+i,u->file_sizes+i+1,(b->count-i-1)*sizeof(u->file_sizes[0]));break;
        }
        batch_remove(b,id);
    } else if(wwiv_key(c,"C"))batch_reset(b);
    else if(wwiv_key(c,"L") || wwiv_key(c,""))batch_list(s);
    else if(wwiv_key(c,"?"))wwiv_pds_menu(s);
    else if(wwiv_key(c,"PROTOCOL") && binary_available(s) && mmm_ui_transfer_protocol(s,c.argument))return;
    else if((wwiv_key(c,"Y") || wwiv_key(c,"O")) && !*c.argument && binary_available(s)) {
        mmm_ui_filer_command(s,"batch",c.argument);
        u->disconnect_after=wwiv_key(c,"O") && s->connection.zmodem_start;
    } else mmm_bad_service_command(s);
}

void wwiv_transfer_finished(Session *s,int ok) {
    WwivUi *u=wwiv_state(s);
    if(u->disconnect_after && ok && !batch_ids(&u->common.files,1).count)
        session_core_close(&s->core);
    u->disconnect_after=0;
}

int wwiv_pds_question(Session *s,WwivCommand c,char *raw) {
    WwivUi *u=wwiv_state(s);
    WwivQuestion question=u->question;
    if(u->common.screen!=FILER_SCREEN)return 0;
    u->question=WWIV_NO_QUESTION;
    uint32_t id;
    if(question==WWIV_PROTOCOL)protocol_answer(s,c);
    else if(question==WWIV_FILE_ID) {
        if(mmm_number(raw,&id))file_detail(s,id,1);
        else if(!wwiv_key(c,"Q"))mmm_bad_service_command(s);
    } else if(question==WWIV_FILE_DATE) {
        if(!wwiv_key(c,"Q") && strlen(raw)==10)wwiv_setting(s,WWIV_FILE_DATE_SET,raw,0);
        else if(!wwiv_key(c,"Q"))mmm_bad_service_command(s);
    } else if(question==WWIV_FILE_DELETE) {
        if(wwiv_key(c,"Y") && !*c.argument)mmm_simple_operation(s,'Y',VAULT_CMD_DELETE,u->file_delete,JOB_FILES);
    } else return 0;
    return 1;
}

void wwiv_pds_line(Session *s,WwivCommand c) {
    WwivUi *u=wwiv_state(s);MmmUi *m=&u->common;uint32_t id;
    if(u->pds_batch) { batch_command(s,c);return; }
    if(wwiv_key(c,"?"))wwiv_pds_menu(s);
    else if(wwiv_key(c,"Q"))wwiv_home(s);
    else if(wwiv_key(c,"*"))list_dirs(s,0,0);
    else if(wwiv_key(c,"MORE") && u->file_next_is_dirs && u->dir_next)
        list_dirs(s,u->dir_next,u->dir_base+u->dir_count);
    else if(wwiv_key(c,"MORE") && !u->file_next_is_dirs && u->file_next)files_page(s,u->file_next);
    else if(!*c.argument && mmm_number(c.key,&id))enter_dir(s,id);
    else if(wwiv_key(c,"L")) { m->file_action=VAULT_CMD_IN;files_page(s,0); }
    else if(wwiv_key(c,"B") && mmm_number(c.argument,&id))file_detail(s,id,0);
    else if(wwiv_key(c,"D") && binary_available(s)) {
        if(mmm_number(c.argument,&id))file_detail(s,id,1);
        else if(!*c.argument)u->question=WWIV_FILE_ID;
        else mmm_bad_service_command(s);
    } else if(wwiv_key(c,"U") && binary_available(s) && mmm_ui_text_valid(c.argument,240) && !strchr(c.argument,'|')) {
        strcpy(u->upload_text,c.argument);protocol_menu(s,1);
    } else if((wwiv_key(c,"S") || wwiv_key(c,"F")) && *c.argument &&
              mmm_ui_text_valid(c.argument,80) && !strchr(c.argument,'|')) {
        strcpy(m->file_filter,c.argument);m->file_action=wwiv_key(c,"S")?VAULT_CMD_SEARCH_NAME:VAULT_CMD_SEARCH_DESCRIPTION;
        files_page(s,0);
    } else if(wwiv_key(c,"N") && !*c.argument)wwiv_setting(s,WWIV_FILE_DATE_GET,NULL,0);
    else if(wwiv_key(c,"P")) {
        if(!*c.argument)u->question=WWIV_FILE_DATE;
        else if(strlen(c.argument)==10)wwiv_setting(s,WWIV_FILE_DATE_SET,c.argument,0);
        else mmm_bad_service_command(s);
    } else if(wwiv_key(c,"X") && !*c.argument) { u->pds_batch=1;wwiv_pds_menu(s);batch_list(s); }
    else if(wwiv_key(c,"RESUME") && binary_available(s) && mmm_ui_filer_command(s,"resume",c.argument))return;
    else if(wwiv_key(c,"UNLOCK") && !*c.argument && mmm_ui_filer_command(s,"unlock",c.argument))return;
    else if(wwiv_key(c,"R") && mmm_number(c.argument,&id)) { u->file_delete=id;u->question=WWIV_FILE_DELETE; }
    else mmm_bad_service_command(s);
}

static void show_directories(Session *s,const VaultQueryBoards *boards) {
    WwivUi *u=wwiv_state(s);
    u->dir_count=(unsigned)boards->count;u->dir_next=boards->next;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    for(unsigned i=0;i<u->dir_count;i++) {
        const VaultBoard *b=&boards->rows[i];
        strcpy(u->dirs[i],b->name);
        strcpy(u->labels[i],*b->display?b->display:*b->name?b->name:"/");
        rows[i]=(DisplayListRow){.number=u->dir_base+i+1,.title=*b->name?b->name:"/",.description=u->labels[i]};
    }
    if(session_display_emit_list(s,DISPLAY_DIRECTORY_ROWS,(DisplayListView){.next=boards->next},rows,boards->count))return;
    session_menu_heading(s,"WWIV | PDS directories","WWIV | PDSディレクトリ");
    for(unsigned i=0;i<u->dir_count;i++) {
        const DisplayListRow *row=&rows[i];
        char line[165];snprintf(line,sizeof(line),"%4u : %s  [%s]\r\n",row->number,row->description,row->title);
        session_menu_wrap(s,line);
    }
    if(boards->next)mmm_say(s,"MORE  Next directories\r\n","MORE  次のディレクトリ\r\n");
}

static void show_files(Session *s,const VaultQueryFiles *files) {
    WwivUi *u=wwiv_state(s);
    u->file_next=files->next;
    if(mmm_render_vault_files(s,files))return;
    session_menu_heading(s,"WWIV | PDS files","WWIV | PDSファイル一覧");
    mmm_say(s,"   ID      Bytes  Filename\r\n","   ID     バイト  ファイル名\r\n");
    for(unsigned i=0;i<files->count;i++) {
        const VaultEntry *file=&files->rows[i];char line[sizeof(file->name)+sizeof(file->description)+32];
        snprintf(line,sizeof(line),"%5u %10u  %s\r\n    %s\r\n",file->id,file->size,file->name,file->description);
        session_menu_wrap(s,line);
    }
    if(!files->count)mmm_say(s,"No matching files.\r\n","該当するファイルはありません。\r\n");
    if(files->next)mmm_say(s,"MORE  Next files\r\n","MORE  次のファイル\r\n");
}

void wwiv_pds_result(Session *s,MmmJob job,const OperationResult *r,SessionResultView result) {
    WwivUi *u=wwiv_state(s);MmmUi *m=&u->common;
    const OperationPage *p=result.page;
    if(job==JOB_WWIV_SETTING) {
        u->file_since=r->since;
        if(r->service_action==WWIV_FILE_DATE_GET) { m->file_action=VAULT_CMD_NEWS;files_page(s,0); }
        else mmm_say(s,"New-file date saved.\r\n","新着ファイルの基準日を保存しました。\r\n");
    } else if(p && p->kind==OPERATION_PAGE_FILE_BOARDS)show_directories(s,&p->data.file_boards);
    else if(p && p->kind==OPERATION_PAGE_FILES)show_files(s,&p->data.files);
    else if(p && p->kind==OPERATION_PAGE_FILE_CHILDREN) {
        strcpy(m->file_path,m->requested_path);
        u->dir_selected=u->dir_pending;
        strcpy(u->dir_label,u->pending_label);
        u->file_next=0;u->file_next_is_dirs=0;
        wwiv_pds_menu(s);
    } else if(p && p->kind==OPERATION_PAGE_FILE_DETAIL) {
        const VaultEntry *file=&p->data.file_detail.entry;
        if(job==JOB_FILE_ADD) {
            mmm_file_result(s,r,p,1);
            for(unsigned i=0;i<m->files.count;i++)if(m->files.ids[i]==file->id)u->file_sizes[i]=file->size;
        } else {
            mmm_file_result(s,r,p,0);
            if(u->question==WWIV_PROTOCOL)protocol_menu(s,0);
        }
    } else mmm_file_result(s,r,p,0);
}
