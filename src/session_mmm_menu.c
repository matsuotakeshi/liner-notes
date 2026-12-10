#include "session_mmm_internal.h"
#include "terminal_pager.h"
#include <stdio.h>
#include <string.h>

/* MMM-specific presentation. All actions and permissions remain with their
 * existing command handlers. The frame uses cells, never byte offsets. */
typedef struct {
    SessionMenuItem items[2];
} MmmMenuRow;

#define ITEM(key,en,ja) {key,en,ja}
#define ROW(key,en,ja) {{ITEM(key,en,ja),{0}}}
#define PAIR(key,en,ja,key2,en2,ja2) {{ITEM(key,en,ja), ITEM(key2,en2,ja2)}}
#define GAP ROW(NULL,NULL,NULL)
#define PANEL(s,en,ja,rows) mmm_panel(s,en,ja,rows,sizeof(rows)/sizeof((rows)[0]))

static void mmm_padding(Session *s,unsigned width,char fill) {
    char text[80];
    memset(text,fill,width);
    text[width]=0;
    session_impl_queue_text(s,text);
}

static void mmm_panel_row(Session *s,const char *left,size_t bytes,unsigned width,
                         const char *right,unsigned half) {
    char text[512];
    memcpy(text,left,bytes);
    text[bytes]=0;
    session_impl_queue_text(s,"| ");
    session_impl_queue_text(s,text);
    mmm_padding(s,half-terminal_text_width(text),' ');
    if(right) {
        session_impl_queue_text(s," | ");
        session_impl_queue_text(s,right);
        mmm_padding(s,width-half-3-terminal_text_width(right),' ');
    }
    session_impl_queue_text(s," |\r\n");
}

static void mmm_menu_entry(Session *s,const SessionMenuItem *item,unsigned key_width,char *text,size_t capacity) {
    if(!item->key) { *text=0;return; }
    snprintf(text,capacity,"%s%*s%s",item->key,(int)(key_width-terminal_text_width(item->key)+2),"",
             mmm_local(s,item->en,item->ja));
}

static void mmm_panel(Session *s,const char *en,const char *ja,const MmmMenuRow *rows,size_t count) {
    TerminalDimensions size=terminal_dimensions(s->connection.columns,s->connection.rows);
    unsigned width=(size.columns>=77?76:size.columns-1)-4;
    unsigned left=(width-3)/2,right=width-3-left;
    int columns=size.columns>=60;
    char entry[2][256];
    session_menu_wrap(s,mmm_local(s,en,ja));
    session_impl_queue_text(s,"+");mmm_padding(s,width+2,'-');session_impl_queue_text(s,"+\r\n");
    for(size_t start=0;start<count;) {
        size_t end=start;
        unsigned keys[2]={0};
        while(end<count && (rows[end].items[0].key || rows[end].items[1].key)) {
            for(unsigned col=0;col<2;col++) {
                const char *key=rows[end].items[col].key;
                unsigned cells=key?terminal_text_width(key):0;
                if(cells>keys[col])keys[col]=cells;
            }
            end++;
        }
        int paired=columns && keys[0] && keys[1];
        for(size_t i=start;i<end && paired;i++) {
            for(unsigned col=0;col<2;col++) {
                mmm_menu_entry(s,&rows[i].items[col],keys[col],entry[col],sizeof(entry[col]));
                if(terminal_text_width(entry[col])>(col?right:left))paired=0;
            }
        }
        if(paired) {
            for(size_t i=start;i<end;i++) {
                for(unsigned col=0;col<2;col++)
                    mmm_menu_entry(s,&rows[i].items[col],keys[col],entry[col],sizeof(entry[col]));
                mmm_panel_row(s,entry[0],strlen(entry[0]),width,entry[1],left);
            }
        } else {
            for(unsigned col=0;col<2;col++) {
                for(size_t i=start;i<end;i++) {
                    const SessionMenuItem *item=&rows[i].items[col];
                    if(!item->key)continue;
                    mmm_menu_entry(s,item,keys[col],entry[0],sizeof(entry[0]));
                    if(terminal_text_width(entry[0])>width)
                        mmm_menu_entry(s,item,terminal_text_width(item->key),entry[0],sizeof(entry[0]));
                    const char *text=entry[0];
                    while(*text) {
                        size_t bytes=terminal_wrap_prefix(text,strlen(text),width);
                        mmm_panel_row(s,text,bytes,width,NULL,width);
                        text+=bytes;
                        while(*text==' ')text++;
                    }
                }
            }
        }
        start=end;
        while(start<count && !rows[start].items[0].key && !rows[start].items[1].key)start++;
        if(start<count)mmm_panel_row(s,"",0,width,NULL,width);
    }
    session_impl_queue_text(s,"+");mmm_padding(s,width+2,'-');session_impl_queue_text(s,"+\r\n\r\n");
}

static void mmm_main_panel(Session *s) {
    static const SessionMenuItem numbered[]={
        ITEM("mail","Mail","メール"),ITEM("notes","Notes","ノート"),
        ITEM("filer","Files","保管庫"),ITEM("chat","Chat","チャット"),
        ITEM("term","Settings","環境設定"),ITEM("games","Games","ゲーム"),ITEM("off","Exit","終了")
    };
    MmmMenuRow rows[]={
        GAP,GAP,GAP,GAP,GAP,
        PAIR("new","New notes","新着巡回","talk","Line conference","一行会議"),
        PAIR("open","Open notes","ノートを開く","post","Post","新規投稿"),
        PAIR("pfile","Personal file","個人ファイル","regsign","Signature","署名"),
        GAP,
        PAIR("TOPIC","Notices","伝言板","LN","Extensions","拡張機能"),
        PAIR("UI","Select UI","UI選択","?","Help","ヘルプ")
    };
    char labels[7][64],keys[7][4];
    for(unsigned i=0;i<7;i++) {
        const SessionMenuItem *item=&numbered[i];
        const char *label=mmm_local(s,item->en,item->ja);
        snprintf(keys[i],sizeof(keys[i]),"[%u]",i+1);
        snprintf(labels[i],sizeof(labels[i]),"%s%*s(%s)",label,(int)(14-terminal_text_width(label)),"",item->key);
        rows[i%4].items[i/4]=(SessionMenuItem){keys[i],labels[i],labels[i]};
    }
    if(!board_feature_enabled("mail"))rows[0].items[0]=(SessionMenuItem){0};
    if(!board_feature_enabled("chat"))rows[3].items[0]=(SessionMenuItem){0};
    if(!board_feature_enabled("vault"))rows[2].items[0]=(SessionMenuItem){0};
    if(!session_ui_menu_choice_available(s))rows[10].items[0]=(SessionMenuItem){0};
    PANEL(s,"Liner Notes / MMM","Liner Notes / MMM",rows);
}

static void mmm_notes_panel(Session *s,int board) {
    static const MmmMenuRow listing[]={
        PAIR("Number","Select board","ボードを選ぶ","L","More boards","続き"),
        PAIR("go BOARD","Open board","ボードへ移動","open BOARD","Read notes","ノートを読む"),
        PAIR("post BOARD","Post","投稿","new","New notes","新着巡回"),
        PAIR("scanlist","Scan list","巡回リスト","draft","Draft","下書き"),
        PAIR(".","Up","上へ","/","Main","主メニュー")
    };
    MmmMenuRow selected[]={
        PAIR("[1]","Index","索引","[2]","Post","投稿"),
        PAIR("[3]","Sub-boards","子ボード","new","New notes","新着巡回"),
        PAIR("scanlist","Scan list","巡回リスト","draft","Draft","下書き"),
        PAIR("f/F (index)","Title search","題名検索","open -?","Reading help","読書の書式"),
        GAP,
        PAIR("retitle ID TITLE","Rename","題名変更","withdraw ID confirm","Withdraw","取り下げ"),
        PAIR(".","Up","上へ","/","Main","主メニュー")
    };
    if(!mmm_view(s)->board_has_children)selected[1].items[0]=(SessionMenuItem){0};
    if(board)PANEL(s,"MMM / Board","MMM / ボード",selected);
    else PANEL(s,"MMM / Notes","MMM / ノート",listing);
}

static void mmm_mail_panel(Session *s) {
    static const MmmMenuRow compact[]={
        ROW("inbox / sent","Mail lists","受信／送信一覧"),
        ROW("unread / more","Unread / more","未読／続き"),
        ROW("read ID","Read mail","本文"),
        ROW("send USER","Compose","新規送信"),
        ROW("reply ID","Reply","返信"),
        ROW("find / news","Text / date","検索／日付"),
        ROW("resume / save","Draft / file","下書き／個人保存"),
        ROW("delete / killmail","Delete / withdraw","削除／送信取消"),
        ROW("notify","Notifications","受信通知"),
        ROW("files","Attachments","添付一覧"),
        ROW("get / getall","Download","添付取得"),
        ROW("upload / uploadbatch","Upload","添付登録"),
        ROW("resumebatch","Resume batch","受信再開"),
        ROW("protocol","Protocol","転送方式"),
        ROW("LN","Extensions","拡張機能"),
        ROW(".   /","Up / main","上へ／主へ")
    };
    static const MmmMenuRow rows[]={
        PAIR("inbox","Inbox","受信一覧","send USER","Compose","新規送信"),
        PAIR("sent","Sent","送信一覧","reply ID","Reply","返信"),
        PAIR("unread","Unread","未読","resume","Resume draft","下書き再開"),
        PAIR("read ID","Read","本文","delete ID confirm","Delete","削除"),
        PAIR("find TEXT","Search","本文検索","killmail ID confirm","Withdraw","送信取消"),
        PAIR("news DATE","Since date","日付以降","save ID","Personal file","個人ファイルへ"),
        PAIR("more","Next page","次ページ","notify [on|off]","Notice","受信通知"),
        GAP,
        PAIR("files","Attachments","添付一覧","upload","Upload","添付登録"),
        PAIR("get ID","Download","取得","uploadbatch","Batch upload","一括登録"),
        PAIR("getall MAIL","Get all","一括取得","resumebatch","Resume","受信再開"),
        PAIR("protocol [name]","Protocol","転送方式","LN","Extensions","拡張機能"),
        PAIR(".","Up","上へ","/","Main","主メニュー")
    };
    if(terminal_dimensions(s->connection.columns,s->connection.rows).columns<60)
        PANEL(s,"MMM / Mail","MMM / メール",compact);
    else PANEL(s,"MMM / Mail","MMM / メール",rows);
}

static void mmm_file_panel(Session *s) {
    static const MmmMenuRow compact[]={
        ROW("list / more","Files / more","一覧／続き"),
        ROW("dirs / cd","Browse folders","ディレクトリ"),
        ROW("find PATTERN","Search","検索"),
        ROW("info ID / text ID","Details / text","詳細／本文"),
        ROW("get ID","Download","取得"),
        ROW("put / putbatch","Upload","登録／一括登録"),
        ROW("resume","Resume","転送再開"),
        ROW("add / batch / clear","Batch selection","一括転送"),
        ROW("protocol","Protocol","転送方式"),
        ROW("unlock","Unlock","ロック解除"),
        ROW("LN","Extensions","拡張機能"),
        ROW(".   /","Up / main","上へ／主へ")
    };
    static const MmmMenuRow rows[]={
        PAIR("list","Files","ファイル一覧","get ID","Download","取得"),
        PAIR("dirs","Directories","ディレクトリ","put [text]","Upload","登録"),
        PAIR("cd PATH","Move","移動","resume","Resume","転送再開"),
        PAIR("find PATTERN","Search","検索","putbatch","Batch upload","一括登録"),
        PAIR("info ID","Details","詳細","protocol [name]","Protocol","転送方式"),
        PAIR("text ID","View text","本文","unlock","Unlock","ロック解除"),
        GAP,
        PAIR("add ID","Add to batch","一括に追加","batch","Download batch","一括取得"),
        PAIR("clear","Clear batch","対象を消去","LN","Extensions","拡張機能"),
        PAIR("more","Next page","次ページ",".","Up","上へ")
    };
    if(terminal_dimensions(s->connection.columns,s->connection.rows).columns<60)
        PANEL(s,"MMM / File library","MMM / ファイル保管庫",compact);
    else PANEL(s,"MMM / File library","MMM / ファイル保管庫",rows);
}

static void mmm_settings_panel(Session *s) {
    static const MmmMenuRow rows[]={
        PAIR("size COL ROW","Screen size","端末サイズ","profile [USER]","Profile","プロフィール"),
        PAIR("lang ja|en","Language","言語","set FIELD VALUE","Edit profile","項目変更"),
        PAIR("save","Save","保存","find TEXT","Search profiles","会員検索"),
        PAIR("load","Load","読込","ingroup GROUP","Find by group","グループ検索"),
        GAP,
        PAIR("findfield FIELD TEXT","Find by field","項目で検索","privacy FIELD MODE","Visibility","公開範囲"),
        PAIR(".","Up","上へ","/","Main","主メニュー")
    };
    PANEL(s,"MMM / Terminal settings","MMM / 通信環境設定",rows);
    session_menu_wrap(s,mmm_local(s,"FILER>>: protocol [name] / MAIN>>: regsign (signature)\r\n"
                                    "MODE: private, members, monthday.",
                                    "転送方式は FILER>> の protocol [name]。署名は MAIN>> の regsign。\r\n"
                                    "MODE は private、members、monthday。"));
}

void mmm_editor_panel(Session *s) {
    const MmmUi *m=mmm_view(s);
    const int can_draft=!m->signature_editing && !m->pfile_editing;
    const DisplayMenuView view={.editor_draft=can_draft,.editor_import=!m->pfile_editing,
        .editor_attachments=can_draft && m->mail_to};
    if(session_display_emit_menu(s,DISPLAY_EDITOR_HELP,&view))return;
    MmmMenuRow rows[]={
        PAIR("l/p [range]","Show lines","行を表示","a/u","Add lines","追加入力"),
        PAIR("i[number]","Insert","挿入","d[range]","Delete","行削除"),
        PAIR("r[range] OLD NEW","Replace","置換","w","Save","保存"),
        PAIR("q","Discard","破棄","g","Insert personal file","個人ファイル取込"),
        PAIR("s","Save draft","下書き保存","attach/detach ID","Attachments","添付の選択・解除")
    };
    if(m->pfile_editing)rows[3].items[1]=(SessionMenuItem){0};
    if(!m->mail_to)rows[4].items[1]=(SessionMenuItem){0};
    mmm_panel(s,"MMM / Editor","MMM / エディタ",rows,(m->signature_editing || m->pfile_editing)?4:5);
}

static void mmm_chat_panel(Session *s) {
    static const MmmMenuRow rows[]={
        PAIR("/who","Connections","接続一覧","/wire ID TEXT","Private message","個別送信"),
        PAIR("/leave","Leave","退出","?","Help","ヘルプ")
    };
    PANEL(s,"MMM / Chat","MMM / チャット",rows);
    mmm_say(s,"Enter text to chat.\r\n","本文を入力して発言。\r\n");
}

void mmm_conference_panel(Session *s) {
    static const MmmMenuRow rooms[]={
        PAIR("Number or e","Enter room","部屋に入る","r","Rooms","部屋一覧"),
        PAIR("n","Unread scan","未読巡回","a","Mark read","既読にする"),
        ROW("q","Exit","終了")
    };
    static const MmmMenuRow room[]={
        PAIR("/r","History","履歴","/n","Unread","未読"),
        PAIR("/a","Mark read","既読にする","/l","Rooms","部屋一覧"),
        ROW("/q","Exit","退出")
    };
    if(mmm_view(s)->conference_room) {
        PANEL(s,"MMM / Line conference","MMM / 一行会議",room);
        mmm_say(s,"Enter text to post.\r\n","本文を入力して発言。\r\n");
    } else PANEL(s,"MMM / Line conference","MMM / 一行会議",rooms);
}

void mmm_manage_panel(Session *s) {
    static const MmmMenuRow rows[]={
        PAIR("info [BOARD]","Board info","ボード情報","audit [CURSOR]","Audit","操作履歴"),
        PAIR("hide NOTE","Hide","非表示","restore NOTE","Restore","表示を戻す"),
        PAIR("inspect NOTE","Inspect","記事確認","group USER GROUP","Join group","グループ追加"),
        ROW("ungroup USER GROUP","Remove group","グループから解除"),
        GAP,
        PAIR("members [CURSOR]","Members","会員一覧","member USER","Member info","会員詳細"),
        PAIR("applications [CURSOR]","Applications","入会申請","approve USER","Approve","承認"),
        PAIR("suspend USER","Suspend","停止","reinstate USER","Reinstate","停止解除"),
        ROW("boardset FIELDS","Board settings","ボード設定")
    };
    mmm_panel(s,"MMM / Management","MMM / 管理",rows,s->core.admin?sizeof(rows)/sizeof(rows[0]):4);
}

void mmm_extensions_panel(Session *s) {
    if(mmm_view(s)->screen==MAIL_SCREEN) {
        static const MmmMenuRow rows[]={
            PAIR("LN FILES [ID]","Attachments","添付一覧","LN UPLOAD","Upload","受信"),
            PAIR("LN RESUME","Resume draft","下書き再開","LN GET ID","Download","取得"),
            ROW("LN GETALL ID","Download all","一括取得")
        };
        PANEL(s,"MMM / Liner Notes extensions","MMM / Liner Notes拡張",rows);
    } else if(mmm_view(s)->screen==FILER_SCREEN) {
        static const MmmMenuRow rows[]={
            PAIR("LN FIND PATTERN","Search","検索","LN ADD ID","Select file","一括対象に追加"),
            PAIR("LN BATCH","Batch","一括転送","LN RESUME","Resume","転送再開")
        };
        PANEL(s,"MMM / Liner Notes extensions","MMM / Liner Notes拡張",rows);
    } else {
        MmmMenuRow rows[]={
            PAIR("LN SIGNATURE","Signature","署名","LN PROFILE [ID]","Profile","会員情報"),
            PAIR("LN TALK","Line conference","一行会議","LN GAMES","Games","ゲーム"),
            PAIR("LN ONLINE","Connections","接続一覧","LN CALL REASON","Call SYSOP","SYSOP呼出"),
            ROW("LN TELEGRAM ON|OFF","Receive telegrams","電報受信設定"),
            ROW("LN MANAGE","Management","管理")
        };
        size_t count=board_feature_enabled("chat")?4:2;
        if(s->core.admin || s->core.sigop) { rows[count]=rows[4];count++; }
        mmm_panel(s,"MMM / Liner Notes extensions","MMM / Liner Notes拡張",rows,count);
    }
}

void mmm_ui_choice_panel(Session *s,const char *const *names,unsigned count) {
    MmmMenuRow rows[SESSION_UI_MAX+4]={0};
    char numbers[SESSION_UI_MAX][8];
    unsigned used=0;
    for(unsigned i=0;i<count;i++) {
        snprintf(numbers[i],sizeof(numbers[i]),"%u.",i+1);
        rows[used].items[0]=(SessionMenuItem){numbers[i],names[i],names[i]};
        used++;
    }
    rows[used++]=(MmmMenuRow)GAP;
    rows[used++]=(MmmMenuRow)ROW("UI NUMBER/ID","Select UI","番号・識別子で選ぶ");
    rows[used++]=(MmmMenuRow)PAIR("UI RESET","Default","既定に戻す","UI CANCEL","Cancel","中止");
    mmm_panel(s,"MMM / Terminal UI","MMM / 端末UI選択",rows,used);
}

int mmm_framed_menu(Session *s) {
    switch(mmm_view(s)->screen) {
    case MAIN_SCREEN: mmm_main_panel(s);return 1;
    case NOTES_SCREEN: mmm_notes_panel(s,0);return 1;
    case BOARD_SCREEN: mmm_notes_panel(s,1);return 1;
    case MAIL_SCREEN: mmm_mail_panel(s);return 1;
    case FILER_SCREEN: mmm_file_panel(s);return 1;
    case TERM_SCREEN: mmm_settings_panel(s);return 1;
    case CHAT_SCREEN: mmm_chat_panel(s);return 1;
    case GAMES_SCREEN: {
        static const MmmMenuRow rows[]={
            PAIR("Number","Start game","番号で起動","Enter","Refresh","再表示"),
            ROW(".","Up","上へ")
        };
        PANEL(s,"MMM / Games","MMM / ゲーム",rows);return 1;
    }
    default:return 0;
    }
}
#undef PANEL
#undef GAP
#undef PAIR
#undef ROW
#undef ITEM
