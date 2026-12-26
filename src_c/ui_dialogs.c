#include "sc3k_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__ARM_NEON)
#include <arm_neon.h>
#endif

/* Five columns per glyph, least significant bit at the top. */
static const uint8_t font[96][5] = {
 ['!'-32]={0,0,95,0,0}, ['"'-32]={0,7,0,7,0}, ['#'-32]={20,127,20,127,20},
 ['$'-32]={36,42,127,42,18}, ['%'-32]={35,19,8,100,98}, ['&'-32]={54,73,85,34,80},
 ['\''-32]={0,5,3,0,0}, ['('-32]={0,28,34,65,0}, [')'-32]={0,65,34,28,0},
 ['*'-32]={20,8,62,8,20}, ['+'-32]={8,8,62,8,8}, [','-32]={0,80,48,0,0},
 ['-'-32]={8,8,8,8,8}, ['.'-32]={0,96,96,0,0}, ['/'-32]={32,16,8,4,2},
 ['0'-32]={62,81,73,69,62}, ['1'-32]={0,66,127,64,0}, ['2'-32]={66,97,81,73,70},
 ['3'-32]={33,65,69,75,49}, ['4'-32]={24,20,18,127,16}, ['5'-32]={39,69,69,69,57},
 ['6'-32]={60,74,73,73,48}, ['7'-32]={1,113,9,5,3}, ['8'-32]={54,73,73,73,54},
 ['9'-32]={6,73,73,41,30}, [':'-32]={0,54,54,0,0}, [';'-32]={0,86,54,0,0},
 ['<'-32]={8,20,34,65,0}, ['='-32]={20,20,20,20,20}, ['>'-32]={0,65,34,20,8},
 ['?'-32]={2,1,81,9,6}, ['@'-32]={50,73,121,65,62},
 ['A'-32]={126,17,17,17,126}, ['B'-32]={127,73,73,73,54}, ['C'-32]={62,65,65,65,34},
 ['D'-32]={127,65,65,34,28}, ['E'-32]={127,73,73,73,65}, ['F'-32]={127,9,9,9,1},
 ['G'-32]={62,65,73,73,122}, ['H'-32]={127,8,8,8,127}, ['I'-32]={0,65,127,65,0},
 ['J'-32]={32,64,65,63,1}, ['K'-32]={127,8,20,34,65}, ['L'-32]={127,64,64,64,64},
 ['M'-32]={127,2,12,2,127}, ['N'-32]={127,4,8,16,127}, ['O'-32]={62,65,65,65,62},
 ['P'-32]={127,9,9,9,6}, ['Q'-32]={62,65,81,33,94}, ['R'-32]={127,9,25,41,70},
 ['S'-32]={70,73,73,73,49}, ['T'-32]={1,1,127,1,1}, ['U'-32]={63,64,64,64,63},
 ['V'-32]={31,32,64,32,31}, ['W'-32]={63,64,56,64,63}, ['X'-32]={99,20,8,20,99},
 ['Y'-32]={7,8,112,8,7}, ['Z'-32]={97,81,73,69,67}, ['['-32]={0,127,65,65,0},
 ['\\'-32]={2,4,8,16,32}, [']'-32]={0,65,65,127,0}, ['^'-32]={4,2,1,2,4},
 ['_'-32]={64,64,64,64,64}, ['`'-32]={0,1,2,4,0}, ['{'-32]={0,8,54,65,0},
 ['|'-32]={0,0,127,0,0}, ['}'-32]={0,65,54,8,0}, ['~'-32]={8,4,8,16,8}
};

typedef struct { int x,y,w,h; } rect_t;
enum { BG=0xffb7aaa0u, FACE=0xffd6cac0u, DARK=0xff51473fu, LIGHT=0xfff5eee8u, INK=0xff201a16u, BAR=0xff805332u };
static void fill_rect(uint32_t *fb,int fw,int fh,rect_t r,uint32_t c) {
    if (!fb || fw<=0 || fh<=0 || r.w<=0 || r.h<=0) return;
    int64_t x0=r.x,y0=r.y,x1=x0+r.w,y1=y0+r.h;
    if(x0<0)x0=0;
    if(y0<0)y0=0;
    if(x1>fw)x1=fw;
    if(y1>fh)y1=fh;
    if (x0 >= x1 || y0 >= y1) return;
#if defined(__SSE2__)
    __m128i pixels = _mm_set1_epi32((int)c);
#elif defined(__ARM_NEON)
    uint32x4_t pixels = vdupq_n_u32(c);
#endif
    for (int64_t y=y0; y<y1; ++y) {
        uint32_t *row = fb + (size_t)y * (size_t)fw;
        int64_t x = x0;
#if defined(__SSE2__)
        for (; x <= x1 - 4; x += 4) _mm_storeu_si128((__m128i *)(void *)(row + x), pixels);
#elif defined(__ARM_NEON)
        for (; x <= x1 - 4; x += 4) vst1q_u32(row + x, pixels);
#endif
        for (; x < x1; ++x) row[x] = c;
    }
}
static void bevel_box(uint32_t *fb,int w,int h,rect_t r,uint32_t c) {
    fill_rect(fb,w,h,r,c); fill_rect(fb,w,h,(rect_t){r.x,r.y,r.w,1},LIGHT);
    fill_rect(fb,w,h,(rect_t){r.x,r.y,1,r.h},LIGHT); fill_rect(fb,w,h,(rect_t){r.x,r.y+r.h-1,r.w,1},DARK);
    fill_rect(fb,w,h,(rect_t){r.x+r.w-1,r.y,1,r.h},DARK);
}
static void draw_line(uint32_t *fb,int w,int h,int x0,int y0,int x1,int y1,uint32_t c) {
    int dx=x1>x0?x1-x0:x0-x1, sx=x0<x1?1:-1, dy=-(y1>y0?y1-y0:y0-y1), sy=y0<y1?1:-1, e=dx+dy;
    for (;;) { fill_rect(fb,w,h,(rect_t){x0,y0,1,1},c); if(x0==x1 && y0==y1) break; int e2=2*e; if(e2>=dy){e+=dy;x0+=sx;} if(e2<=dx){e+=dx;y0+=sy;} }
}
static void draw_text_clip(uint32_t *fb,int w,int h,int x,int y,const char *s,uint32_t c,int right) {
    if(!s)return;
    for (;*s;s++) { unsigned char ch=(unsigned char)*s; if(ch>='a'&&ch<='z')ch=(unsigned char)(ch-'a'+'A'); if(ch<32||ch>127)ch='?';
        int first=0,last=4; while(first<5&&!font[ch-32][first])first++; while(last>=first&&!font[ch-32][last])last--;
        int width=last>=first?last-first+1:0; if(x+width>right)break;
        for(int pass=c==LIGHT?0:1;pass<2;pass++) for(int col=first;col<=last;col++) for(int row=0;row<7;row++) if(font[ch-32][col]&(1u<<row)) { int dx=x+col-first+(pass==0); if(dx<right)fill_rect(fb,w,h,(rect_t){dx,y+row+(pass==0),1,1},pass==0?0xff2b1a0eu:c); }
        x+=width?width+1:3;
    }
}
static void draw_text(uint32_t *fb,int w,int h,int x,int y,const char *s,uint32_t c) { draw_text_clip(fb,w,h,x,y,s,c,w); }
static bool hit_rect(rect_t r,int x,int y) { return x>=r.x && y>=r.y && (int64_t)x<(int64_t)r.x+r.w && (int64_t)y<(int64_t)r.y+r.h; }
static int hover_x,hover_y;
static bool has_hover;
static void draw_button(uint32_t *fb,int w,int h,rect_t r,const char *s,bool on) { if(r.w<=0||r.h<=0)return; bevel_box(fb,w,h,r,on?0xff8fc3a0u:has_hover&&hit_rect(r,hover_x,hover_y)?0xffe8ddd3u:FACE); draw_text_clip(fb,w,h,r.x+4,r.y+(r.h-7)/2,s,INK,r.x+r.w-3); }
static rect_t modal_rect(int w,int h) { int mw=w<680?w:680, mh=h<460?h:460; if(mw<0)mw=0; if(mh<0)mh=0; return (rect_t){(w-mw)/2,(h-mh)/2,mw,mh}; }
static rect_t modal_rect_ui(const sc3k_ui_state_t *ui,int w,int h) {
    rect_t m=modal_rect(w,h); int64_t x=(int64_t)m.x+ui->dialog_off_x,y=(int64_t)m.y+ui->dialog_off_y;
    if(x<0)x=0;
    if(y<0)y=0;
    if(x>w-m.w)x=w-m.w;
    if(y>h-m.h)y=h-m.h;
    m.x=(int)x; m.y=(int)y; return m;
}
void sc3k_ui_dialog_drag(sc3k_ui_state_t *ui,int x,int y,bool down,int fw,int fh) {
    if(!ui)return;
    if(!down){ui->dialog_dragging=false;return;}
    if(!ui->dialog_dragging||fw<=0||fh<=0)return;
    rect_t m=modal_rect_ui(ui,fw,fh), base=modal_rect(fw,fh);
    int64_t nx=(int64_t)m.x+x-ui->dialog_drag_x,ny=(int64_t)m.y+y-ui->dialog_drag_y;
    if(nx<0)nx=0;
    if(ny<0)ny=0;
    if(nx>fw-m.w)nx=fw-m.w;
    if(ny>fh-m.h)ny=fh-m.h;
    ui->dialog_off_x=(int32_t)(nx-base.x); ui->dialog_off_y=(int32_t)(ny-base.y); ui->dialog_drag_x=x; ui->dialog_drag_y=y;
}
static const char *titles[]={"", "BUDGET", "CHARTS", "DATAMAPS", "ADVISORS", "ORDINANCES", "LOANS AND DEALS", "LANDMARKS", "DISASTERS", "LOAD CITY", "SAVE CITY", "NEW CITY", "JUKEBOX", "PETITIONS & SCENARIO", "CHEAT CONSOLE"};
static const char *depts[]={"POLICE","FIRE","HEALTH","EDUCATION","TRANSPORT","UTILITIES"};
static const char *series[]={"POP","FUNDS","RCI","POL/CRIME","EQ/LE","UTIL"};
static const char *maps[]={"NONE","TRAFFIC","LAND VALUE","POLLUTION","CRIME","POWER","WATER","UNDERGROUND","FIRE HAZARD","AURA","CONTOURS","DISTRICTS","BORDERS"};
static const uint32_t mapbits[]={0,SC3K_OVERLAY_TRAFFIC,SC3K_OVERLAY_LAND_VALUE,SC3K_OVERLAY_POLLUTION,SC3K_OVERLAY_CRIME,SC3K_OVERLAY_POWER_GRID,SC3K_OVERLAY_WATER_GRID,SC3K_OVERLAY_UNDERGROUND,SC3K_OVERLAY_FIRE_HAZARD,SC3K_OVERLAY_AURA,SC3K_OVERLAY_CONTOURS,SC3K_OVERLAY_DISTRICTS,SC3K_OVERLAY_BORDERS};
static rect_t button(rect_t m,int x,int y,int w,int h) {
    if(m.w<680){x=(int)((int64_t)x*m.w/680);w=(int)((int64_t)w*m.w/680);if(w<1)w=1;}
    if(m.h<460){y=(int)((int64_t)y*m.h/460);h=(int)((int64_t)h*m.h/460);if(h<1)h=1;}
    if(x<0)x=0;
    if(y<0)y=0;
    if(x+w>m.w)w=m.w>x?m.w-x:0;
    if(y+h>m.h)h=m.h>y?m.h-y:0;
    return (rect_t){m.x+x,m.y+y,w,h};
}
static void portrait(uint32_t *fb,int w,int h,rect_t m,int id,unsigned severity) {
    static const uint32_t suits[]={0xff704a36u,0xff3d5147u,0xff8a6253u,0xff4a456au,0xff385c73u,0xff5b626bu,0xff665040u};
    static const uint32_t hair[]={0xff35231bu,0xff253544u,0xff42617au,0xff26343au,0xff566b80u,0xff33485du,0xff262d36u};
    rect_t frame=button(m,20,82,58,58);bevel_box(fb,w,h,frame,DARK);
    for(int y=2;y<56;y++)fill_rect(fb,w,h,button(m,22,82+y,54,1),0xff000000u|((uint32_t)(160+y/3)<<16)|((uint32_t)(180+y/3)<<8)|(uint32_t)(190+y/3));
    fill_rect(fb,w,h,button(m,27,125,44,13),suits[id]);
    fill_rect(fb,w,h,button(m,40,120,18,14),0xffe6d8cbu);
    fill_rect(fb,w,h,button(m,47,124,4,12),0xff4040b0u);
    fill_rect(fb,w,h,button(m,36,95,26,28),hair[id]);
    fill_rect(fb,w,h,button(m,39,99,20,21),0xff9ec7e8u);
    fill_rect(fb,w,h,button(m,42,118,14,4),0xff9ec7e8u);
    fill_rect(fb,w,h,button(m,38,95,22,5),hair[id]);
    if(id%3==0)fill_rect(fb,w,h,button(m,38,99,5,8),hair[id]);
    if(id%3==1)fill_rect(fb,w,h,button(m,54,99,6,6),hair[id]);
    fill_rect(fb,w,h,button(m,43,107,3,2),INK);fill_rect(fb,w,h,button(m,53,107,3,2),INK);
    if(id==0||id==6){fill_rect(fb,w,h,button(m,41,105,7,1),INK);fill_rect(fb,w,h,button(m,51,105,7,1),INK);fill_rect(fb,w,h,button(m,48,107,3,1),INK);}
    if(id==1||id==4){fill_rect(fb,w,h,button(m,38,94,23,5),0xff45cdebu);fill_rect(fb,w,h,button(m,35,99,29,2),0xff45cdebu);}
    fill_rect(fb,w,h,button(m,65,130,7,7),severity>=2?0xff3030d0u:severity==1?0xff20a8e8u:0xff40b050u);
}
static bool retail_portrait(uint32_t *fb,int w,int h,rect_t m,const sc3k_ui_state_t *ui,int id,unsigned severity,int aura) {
    const sc3k_sprite_t *sp=ui->assets?sc3k_assets_get_sprite_tgi(ui->assets,0x52db60a0u,0x62b9da24u,(uint32_t)((id+1)<<8)|0x01u):NULL;
    if(!sp||!sp->rgba||sp->width<4||!sp->height)return false;
    int frame_w=sp->width/4;
    if(frame_w<=0)return false;
    rect_t frame=button(m,20,82,58,58);bevel_box(fb,w,h,frame,DARK);
    rect_t inner={frame.x+2,frame.y+2,frame.w-4,frame.h-4};
    if(inner.w<=0||inner.h<=0)return true;
    unsigned selected=severity>=2?3:severity==1?2:aura>=15?0:1;
    for(int y=0;y<inner.h;y++)for(int x=0;x<inner.w;x++){
        int xx=inner.x+x,yy=inner.y+y;
        if(xx<0||yy<0||xx>=w||yy>=h)continue;
        size_t sx=(size_t)selected*(size_t)frame_w+(size_t)x*(size_t)frame_w/(size_t)inner.w;
        size_t sy=(size_t)y*(size_t)sp->height/(size_t)inner.h;
        uint32_t p=sp->rgba[sy*sp->width+sx];unsigned a=p>>24;
        if(!a)continue;
        size_t at=(size_t)yy*(size_t)w+(size_t)xx;uint32_t bg=fb[at],out=0xff000000u;
        for(int s=0;s<24;s+=8)out|=((((p>>s)&255u)*a+((bg>>s)&255u)*(255u-a)+127u)/255u)<<s;
        fb[at]=out;
    }
    return true;
}
static void landmark_preview(uint32_t *fb,int w,int h,rect_t m,const sc3k_ui_state_t *ui,const sc3k_sim_ext_t *e) {
    rect_t box=button(m,448,82,210,190);bevel_box(fb,w,h,box,FACE);
    rect_t inner={box.x+2,box.y+2,box.w-4,box.h-4};uint16_t occ=0;bool found=false;
    if(ui->dialog_tab==1)found=ui->assets&&sc3k_assets_landmark_info(ui->assets,(size_t)(ui->dialog_selected>=0?ui->dialog_selected:ui->dialog_scroll),&occ,NULL,NULL,NULL,NULL);
    else if(ui->dialog_tab==0){sc3k_reward_info_t r;if(sc3k_sim_ext_get_reward_info(e,(unsigned)(ui->dialog_selected>=0?ui->dialog_selected:0),&r)){occ=r.occ_id;found=true;}}
    const sc3k_sprite_t *sp=ui->dialog_tab==2 && ui->dialog_selected>=0 ? sc3k_assets_custom_bld_thumb(ui->assets,(size_t)ui->dialog_selected) : found&&ui->assets?sc3k_assets_get_occupant_sprite(ui->assets,occ,2,0):NULL;
    if(!sp||!sp->rgba||!sp->width||!sp->height||inner.w<=0||inner.h<=0){draw_text_clip(fb,w,h,inner.x+4,inner.y+4,"NO PREVIEW",INK,inner.x+inner.w);return;}
    int dw=inner.w,dh=(int)((int64_t)dw*sp->height/sp->width);if(dh>inner.h){dh=inner.h;dw=(int)((int64_t)dh*sp->width/sp->height);}if(dw<1)dw=1;if(dh<1)dh=1;
    int ox=inner.x+(inner.w-dw)/2,oy=inner.y+(inner.h-dh)/2;
    for(int y=0;y<dh;y++)for(int x=0;x<dw;x++){int xx=ox+x,yy=oy+y;if(xx<0||yy<0||xx>=w||yy>=h||xx<inner.x||yy<inner.y||xx>=inner.x+inner.w||yy>=inner.y+inner.h)continue;uint32_t p=sp->rgba[(size_t)(y*sp->height/dh)*sp->width+x*sp->width/dw];unsigned a=p>>24;if(!a)continue;size_t at=(size_t)yy*(size_t)w+(size_t)xx;uint32_t bg=fb[at],out=0xff000000u;for(int s=0;s<24;s+=8)out|=((((p>>s)&255u)*a+((bg>>s)&255u)*(255u-a)+127u)/255u)<<s;fb[at]=out;}
}
static bool landmark_selected_occ(const sc3k_ui_state_t *ui,const sc3k_sim_ext_t *e,uint16_t *occ) {
    if(ui->dialog_selected<0)return false;
    if(ui->dialog_tab==2)return sc3k_assets_custom_bld_info(ui->assets,(size_t)ui->dialog_selected,occ,NULL,0,NULL,0);
    if(ui->dialog_tab==1)return sc3k_assets_landmark_info(ui->assets,(size_t)ui->dialog_selected,occ,NULL,NULL,NULL,NULL);
    sc3k_reward_info_t r;if(!sc3k_sim_ext_get_reward_info(e,(unsigned)ui->dialog_selected,&r)||!r.unlocked)return false;
    *occ=r.occ_id;return true;
}
static bool mutable(sc3k_ui_state_t *ui) { if(!ui->net_multiplayer)return true; snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"UNAVAILABLE IN MULTIPLAYER"); return false; }
static void queue_ext(sc3k_ui_state_t *ui, sc3k_net_sim_ext_act_t act) { if(ui->net_multiplayer && ui->net_client){snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"HOST ONLY IN MULTIPLAYER");return;} if(!sc3k_ui_push_mp_ext(ui,&act)){snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"ACTION QUEUE FULL");return;} snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"QUEUED FOR TURN"); }
void sc3k_ui_dialog_open(sc3k_ui_state_t *ui,sc3k_dialog_id_t id) { if(!ui)return; if(id<SC3K_DIALOG_NONE||id>SC3K_DIALOG_CHEAT)id=SC3K_DIALOG_NONE; if(id==SC3K_DIALOG_BUDGET && !ui->net_multiplayer && ui->sim_ext && ui->sim_ext->tutorial_active)ui->sim_ext->tutorial_mask|=1u<<4; ui->active_dialog=id; if(id==SC3K_DIALOG_CHEAT)ui->cheat_buf[0]=0; ui->dialog_off_x=ui->dialog_off_y=0; ui->dialog_dragging=false; ui->dialog_tab=0; ui->dialog_scroll=0; ui->dialog_selected=-1; ui->new_city_text_field=0; ui->dialog_status_msg[0]=0; if(!ui->chart_series_mask)ui->chart_series_mask=0x3f; if(!ui->new_city_draft.map_size){ui->new_city_draft.map_size=128;ui->new_city_draft.start_year=2000;ui->new_city_draft.tree_density=50;} if(!ui->new_city_draft.start_year)ui->new_city_draft.start_year=2000; if(!ui->new_city_draft.city_name[0])snprintf(ui->new_city_draft.city_name,sizeof(ui->new_city_draft.city_name),"New City"); if(!ui->new_city_draft.mayor_name[0])snprintf(ui->new_city_draft.mayor_name,sizeof(ui->new_city_draft.mayor_name),"Mayor"); if(!ui->save_name_buf[0])snprintf(ui->save_name_buf,sizeof(ui->save_name_buf),"my_city"); }
void sc3k_ui_dialog_close(sc3k_ui_state_t *ui) { if(ui){ui->active_dialog=SC3K_DIALOG_NONE; ui->dialog_off_x=ui->dialog_off_y=0; ui->dialog_dragging=false; ui->dialog_has_hover=false; ui->new_city_text_field=0;} }
bool sc3k_ui_dialog_text_active(const sc3k_ui_state_t *ui) { return ui && ((ui->active_dialog==SC3K_DIALOG_NEW_CITY && ui->new_city_text_field!=0) || ui->active_dialog==SC3K_DIALOG_FILES_SAVE || ui->active_dialog==SC3K_DIALOG_CHEAT); }
static bool save_city(sc3k_ui_state_t *ui) {
    if(!mutable(ui))return false;
    const char *s=ui->save_name_buf;
    if(!*s || strstr(s,"..") || strchr(s,'/') || strchr(s,'\\')) { snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"INVALID SAVE NAME"); return false; }
    snprintf(ui->pending_path,sizeof(ui->pending_path),"%s",s); ui->pending_action=SC3K_UI_ACT_SAVE_CITY; return true;
}
bool sc3k_ui_dialog_handle_text(sc3k_ui_state_t *ui,const char *utf8,bool backspace,bool submit) {
    if(!sc3k_ui_dialog_text_active(ui))return false;
    char *buf; size_t cap;
    if(ui->active_dialog==SC3K_DIALOG_CHEAT){buf=ui->cheat_buf;cap=sizeof(ui->cheat_buf);}
    else if(ui->active_dialog==SC3K_DIALOG_FILES_SAVE){buf=ui->save_name_buf;cap=sizeof(ui->save_name_buf);}
    else if(ui->new_city_text_field==1){buf=ui->new_city_draft.city_name;cap=sizeof(ui->new_city_draft.city_name);}
    else if(ui->new_city_text_field==2){buf=ui->new_city_draft.mayor_name;cap=sizeof(ui->new_city_draft.mayor_name);}
    else return true;
    size_t n=strlen(buf); if(backspace && n)buf[--n]=0;
    if(utf8)for(const unsigned char *p=(const unsigned char *)utf8;*p;p++)if(*p>=32 && *p<=126 && !(buf==ui->save_name_buf && (*p=='/' || *p=='\\')) && n+1<cap){buf[n++]=(char)*p;buf[n]=0;}
    if(submit){if(ui->active_dialog==SC3K_DIALOG_FILES_SAVE)save_city(ui);else if(ui->active_dialog!=SC3K_DIALOG_CHEAT)ui->new_city_text_field=0;}
    return true;
}
bool sc3k_ui_dialog_submit_cheat(sc3k_ui_state_t *ui,sc3k_city_state_t *city,sc3k_world_meta_t *meta) {
    if(!ui)return false;
    bool ok=false;
    if(ui->net_multiplayer)snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"CHEATS DISABLED IN MULTIPLAYER");
    else if(city && meta && ui->sim_ext)ok=sc3k_sim_ext_apply_cheat(ui->sim_ext,city,meta,ui->cheat_buf,ui->dialog_status_msg,sizeof(ui->dialog_status_msg));
    sc3k_ui_push_sfx(ui,ok?SC3K_SFX_PETITION_CHEER:SC3K_SFX_ERROR);
    if(ok)ui->cheat_buf[0]=0;
    return ok;
}
static const sc3k_city_entry_t *catalog_entry(const sc3k_ui_state_t *ui,int index) {
    if(!ui->city_catalog || index<0)return NULL;
    for(size_t i=0;i<ui->city_catalog->count;i++)if(ui->city_catalog->entries[i].category==ui->dialog_tab && index--==0)return &ui->city_catalog->entries[i];
    return NULL;
}
void sc3k_ui_dialog_scroll_wheel(sc3k_ui_state_t *ui,int delta) {
    if(!ui || !delta)return;
    size_t count=0,rows=0;
    switch(ui->active_dialog) {
    case SC3K_DIALOG_ORDINANCES: count=SC3K_ORDINANCE_COUNT;rows=6;break;
    case SC3K_DIALOG_LANDMARKS:
        count=ui->dialog_tab==2?sc3k_assets_custom_bld_count(ui->assets):ui->dialog_tab==1?sc3k_assets_landmark_count(ui->assets):SC3K_REWARD_COUNT;
        rows=ui->dialog_tab==2?10:6;break;
    case SC3K_DIALOG_FILES_LOAD:
        if(ui->city_catalog)for(size_t i=0;i<ui->city_catalog->count;i++)if(ui->city_catalog->entries[i].category==ui->dialog_tab)count++;
        rows=8;break;
    default:return;
    }
    size_t max=count>rows?count-rows:0;
    if(ui->dialog_scroll<0)ui->dialog_scroll=0;
    if((size_t)ui->dialog_scroll>max)ui->dialog_scroll=(int)max;
    if(delta>0 && ui->dialog_scroll>0)ui->dialog_scroll--;
    else if(delta<0 && (size_t)ui->dialog_scroll<max)ui->dialog_scroll++;
}
static void arm_building(sc3k_ui_state_t *ui,uint16_t occ) { ui->ctrl.active_tool_cmd=SC3K_CMD_PLACE_BUILDING;ui->ctrl.active_tool_subtype=occ;ui->ctrl.tool_selection_pending=true;sc3k_ui_push_sfx(ui,SC3K_SFX_CLICK);sc3k_ui_dialog_close(ui); }
static void adjust_tax(sc3k_tax_matrix_t *t,int group,int delta) {
    uint8_t *v[]={&t->res_low,&t->res_med,&t->res_high,&t->com_svc_low,&t->com_svc_high,&t->com_off_med,&t->com_off_high,&t->ind_agri,&t->ind_dirty,&t->ind_mfg,&t->ind_ht};
    int start=group==0?0:group==1?3:7, end=group==0?3:group==1?7:11;
    for(int i=start;i<end;i++){int n=(int)*v[i]+delta; if(n<0)n=0; if(n>20)n=20; *v[i]=(uint8_t)n;}
}
bool sc3k_ui_dialog_handle_event(sc3k_ui_state_t *ui,sc3k_city_state_t *city,sc3k_world_meta_t *meta,const sc3k_ui_event_t *ev,int fw,int fh) {
    (void)city; if(!ui||!ev||ui->active_dialog==SC3K_DIALOG_NONE)return false;
    if(ev->kind==SC3K_UI_EV_BACK){sc3k_ui_dialog_close(ui);return true;}
    if(ev->kind==SC3K_UI_EV_NAV_UP || ev->kind==SC3K_UI_EV_NAV_DOWN){sc3k_ui_dialog_scroll_wheel(ui,ev->kind==SC3K_UI_EV_NAV_UP?1:-1);return true;}
    if(ev->kind==SC3K_UI_EV_TAB_PREV || ev->kind==SC3K_UI_EV_TAB_NEXT){
        int count=ui->active_dialog==SC3K_DIALOG_ADVISORS?7:ui->active_dialog==SC3K_DIALOG_LANDMARKS?3:ui->active_dialog==SC3K_DIALOG_FILES_LOAD?5:0;
        if(count){ui->dialog_tab=(ui->dialog_tab+(ev->kind==SC3K_UI_EV_TAB_NEXT?1:count-1))%count;ui->dialog_scroll=0;ui->dialog_selected=-1;}
        return true;
    }
    if(ev->kind!=SC3K_UI_EV_MOUSE_CLICK && ev->kind!=SC3K_UI_EV_TOUCH_TAP)return true;
    rect_t m=modal_rect_ui(ui,fw,fh); int x=ev->x,y=ev->y;
    if(hit_rect(button(m,652,4,24,20),x,y)){sc3k_ui_dialog_close(ui);return true;}
    if(ev->kind==SC3K_UI_EV_MOUSE_CLICK && hit_rect(button(m,3,3,674,23),x,y)){ui->dialog_dragging=true;ui->dialog_drag_x=x;ui->dialog_drag_y=y;return true;}
    sc3k_sim_ext_t *e=ui->sim_ext;
    switch(ui->active_dialog) {
    case SC3K_DIALOG_BUDGET:
        for(int i=0;i<9;i++) for(int d=0;d<2;d++) if(hit_rect(button(m,180+d*74,45+i*29,28,21),x,y)) {
            sc3k_ui_push_sfx(ui,i<3?(d?SC3K_SFX_TAX_BOO:SC3K_SFX_TAX_CHEER):SC3K_SFX_CLICK);
            if(i<3){if(mutable(ui) && meta)adjust_tax(&meta->players[0].taxes,i,d?1:-1);}
            else if(e){if(ui->net_multiplayer)queue_ext(ui,(sc3k_net_sim_ext_act_t){.op=SC3K_EXT_ACT_DEPT_FUNDING,.arg0=(uint8_t)(i-3),.arg1=1,.value=d?5:-5});else{int n=(int)e->dept_funding[i-3]+(d?5:-5); if(n<0)n=0;if(n>120)n=120;sc3k_sim_ext_set_dept_funding(e,(unsigned)(i-3),(uint8_t)n);}}
            return true;
        }
        if(hit_rect(button(m,340,280,130,24),x,y))sc3k_ui_dialog_open(ui,SC3K_DIALOG_ORDINANCES);
        if(hit_rect(button(m,480,280,150,24),x,y))sc3k_ui_dialog_open(ui,SC3K_DIALOG_LOANS_DEALS);
        break;
    case SC3K_DIALOG_CHARTS:
        for(int i=0;i<6;i++)if(hit_rect(button(m,16+i*106,45,100,22),x,y))ui->chart_series_mask^=(uint8_t)(1u<<i);
        break;
    case SC3K_DIALOG_DATAMAPS:
        for(int i=0;i<13;i++)if(hit_rect(button(m,16+(i%3)*205,45+(i/3)*36,195,26),x,y)) { uint32_t all=0;for(int j=1;j<13;j++)all|=mapbits[j]; ui->viewports[0].overlay_mask=(ui->viewports[0].overlay_mask&~all)|mapbits[i]; }
        break;
    case SC3K_DIALOG_ADVISORS:
        for(int i=0;i<7;i++)if(hit_rect(button(m,16+i*91,45,86,22),x,y))ui->dialog_tab=i;
        if(hit_rect(button(m,480,390,180,26),x,y))sc3k_ui_dialog_open(ui,SC3K_DIALOG_PETITION);
        break;
    case SC3K_DIALOG_ORDINANCES:
        if(hit_rect(button(m,16,390,80,24),x,y) && ui->dialog_scroll>0)ui->dialog_scroll--;
        if(hit_rect(button(m,104,390,80,24),x,y) && ui->dialog_scroll<SC3K_ORDINANCE_COUNT-6)ui->dialog_scroll++;
        for(int i=0;i<6;i++)if(hit_rect(button(m,16,45+i*55,30,24),x,y) && e){sc3k_ui_push_sfx(ui,SC3K_SFX_CHECKBOX);if(ui->net_multiplayer)queue_ext(ui,(sc3k_net_sim_ext_act_t){.op=SC3K_EXT_ACT_ORDINANCE,.arg0=(uint8_t)(ui->dialog_scroll+i)});else sc3k_sim_ext_toggle_ordinance(e,(unsigned)(ui->dialog_scroll+i));return true;}
        break;
    case SC3K_DIALOG_LOANS_DEALS:
        if(!e)break;
        for(int i=0;i<SC3K_BUSINESS_DEAL_COUNT;i++)if(hit_rect(button(m,345,250+i*32,310,26),x,y)){sc3k_ui_push_sfx(ui,SC3K_SFX_CHECKBOX);if(ui->net_multiplayer)queue_ext(ui,(sc3k_net_sim_ext_act_t){.op=SC3K_EXT_ACT_SET_DEAL,.arg0=(uint8_t)(10+i)});else sc3k_sim_ext_toggle_business_deal(e,(unsigned)i);return true;}
        for(int i=0;i<3;i++)if(hit_rect(button(m,16+i*150,45,140,24),x,y)){sc3k_ui_push_sfx(ui,SC3K_SFX_CLICK);int32_t amount=(int32_t[]){10000,25000,50000}[i];if(ui->net_multiplayer)queue_ext(ui,(sc3k_net_sim_ext_act_t){.op=SC3K_EXT_ACT_TAKE_LOAN,.value=amount});else if(meta&&!sc3k_sim_ext_take_loan(e,meta,amount))snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"UNABLE TO BORROW");return true;}
        for(int i=0;i<SC3K_MAX_LOANS;i++)if(e->loans[i].active && hit_rect(button(m,430,90+i*35,80,24),x,y)){sc3k_ui_push_sfx(ui,SC3K_SFX_CLICK);if(ui->net_multiplayer)queue_ext(ui,(sc3k_net_sim_ext_act_t){.op=SC3K_EXT_ACT_REPAY_LOAN,.arg0=(uint8_t)i});else if(meta&&!sc3k_sim_ext_repay_loan(e,meta,(size_t)i))snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"UNABLE TO REPAY");return true;}
        for(int i=0;i<3;i++)if(hit_rect(button(m,220,260+i*35,100,24),x,y)){sc3k_ui_push_sfx(ui,SC3K_SFX_CHECKBOX);if(ui->net_multiplayer)queue_ext(ui,(sc3k_net_sim_ext_act_t){.op=SC3K_EXT_ACT_SET_DEAL,.arg0=(uint8_t)i,.arg1=3});else sc3k_sim_ext_set_neighbor_deal(e,(unsigned)i,(uint8_t)((e->deals[i].mode+1)%3));return true;}
        break;
    case SC3K_DIALOG_LANDMARKS:
        for(int i=0;i<3;i++)if(hit_rect(button(m,16+i*190,45,180,24),x,y)){if(ui->dialog_tab!=i){ui->dialog_selected=-1;ui->dialog_scroll=0;}ui->dialog_tab=i;}
        {size_t count=ui->dialog_tab==2?sc3k_assets_custom_bld_count(ui->assets):ui->dialog_tab==1?sc3k_assets_landmark_count(ui->assets):SC3K_REWARD_COUNT;int rows=ui->dialog_tab==2?10:6;if(hit_rect(button(m,16,390,80,24),x,y)&&ui->dialog_scroll>0)ui->dialog_scroll--;if(hit_rect(button(m,104,390,80,24),x,y)&&(size_t)(ui->dialog_scroll+rows)<count)ui->dialog_scroll++;}
        for(int i=0;i<(ui->dialog_tab==2?10:6);i++)if(hit_rect(button(m,16,80+i*(ui->dialog_tab==2?28:36),420,ui->dialog_tab==2?24:28),x,y)){int idx=ui->dialog_scroll+i;uint16_t occ=0;sc3k_reward_info_t r;bool valid=ui->dialog_tab==2?sc3k_assets_custom_bld_info(ui->assets,(size_t)idx,NULL,NULL,0,NULL,0):ui->dialog_tab==1?sc3k_assets_landmark_info(ui->assets,(size_t)idx,NULL,NULL,NULL,NULL,NULL):sc3k_sim_ext_get_reward_info(e,(unsigned)idx,&r);if(valid){if(ui->dialog_selected!=idx){ui->dialog_selected=idx;sc3k_ui_push_sfx(ui,SC3K_SFX_CLICK);}else {if(ui->dialog_tab==2 && ui->net_multiplayer){snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"CUSTOM .BLD SINGLE-PLAYER ONLY");return true;}if(landmark_selected_occ(ui,e,&occ))arm_building(ui,occ);}}return true;}
        if(hit_rect(button(m,456,280,192,26),x,y)){uint16_t occ;if(ui->dialog_tab==2 && ui->net_multiplayer){snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"CUSTOM .BLD SINGLE-PLAYER ONLY");return true;}if(landmark_selected_occ(ui,e,&occ))arm_building(ui,occ);return true;}
        break;
    case SC3K_DIALOG_DISASTERS:
        for(int i=0;i<9;i++)if(hit_rect(button(m,16+(i%3)*205,45+(i/3)*38,195,28),x,y)){if(ui->net_multiplayer && meta && meta->active_map_size){int cx=(int)ui->viewports[0].cam_x,cz=(int)ui->viewports[0].cam_z;if(cx<0)cx=0;if(cz<0)cz=0;if(cx>=meta->active_map_size)cx=meta->active_map_size-1;if(cz>=meta->active_map_size)cz=meta->active_map_size-1;queue_ext(ui,(sc3k_net_sim_ext_act_t){.op=SC3K_EXT_ACT_DISASTER,.arg0=(uint8_t)(i+1),.x=(uint16_t)cx,.y=(uint16_t)cz});}else if(!ui->net_multiplayer){ui->pending_action=SC3K_UI_ACT_TRIGGER_DISASTER;ui->pending_disaster_kind=(uint8_t)(i+1);sc3k_ui_dialog_close(ui);}return true;}
        for(int i=0;i<4;i++)if(hit_rect(button(m,16+i*155,185,145,28),x,y)){if(i<2){ui->dispatch_arm_kind=(uint8_t)(i+1);sc3k_ui_dialog_close(ui);}else if(e && mutable(ui)){if(i==2)sc3k_sim_ext_clear_dispatches(e);else e->auto_disasters=!e->auto_disasters;}return true;}
        break;
    case SC3K_DIALOG_FILES_LOAD:
        for(int i=0;i<5;i++)if(hit_rect(button(m,16+i*125,45,120,24),x,y)){ui->dialog_tab=i;ui->dialog_scroll=0;ui->dialog_selected=-1;}
        if(hit_rect(button(m,16,390,80,24),x,y)&&ui->dialog_scroll>0)ui->dialog_scroll--;
        if(hit_rect(button(m,104,390,80,24),x,y)&&catalog_entry(ui,ui->dialog_scroll+8))ui->dialog_scroll++;
        for(int i=0;i<8;i++)if(hit_rect(button(m,16,80+i*36,600,28),x,y)&&catalog_entry(ui,ui->dialog_scroll+i))ui->dialog_selected=ui->dialog_scroll+i;
        if(hit_rect(button(m,500,390,116,24),x,y)){const sc3k_city_entry_t *entry=catalog_entry(ui,ui->dialog_selected);if(entry && mutable(ui)){snprintf(ui->pending_path,sizeof(ui->pending_path),"%s",entry->path);ui->pending_action=SC3K_UI_ACT_LOAD_CITY;sc3k_ui_dialog_close(ui);}} break;
    case SC3K_DIALOG_FILES_SAVE:
        if(hit_rect(button(m,16,140,120,28),x,y))save_city(ui);
        if(hit_rect(button(m,150,140,120,28),x,y))sc3k_ui_dialog_close(ui);
        if(hit_rect(button(m,16,185,290,26),x,y)){ui->save_retail_compat=!ui->save_retail_compat;sc3k_ui_push_sfx(ui,SC3K_SFX_CHECKBOX);return true;}
        break;
    case SC3K_DIALOG_CHEAT:
        if(hit_rect(button(m,16,140,120,28),x,y)){if(ui->net_multiplayer){snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"CHEATS DISABLED IN MULTIPLAYER");sc3k_ui_push_sfx(ui,SC3K_SFX_ERROR);}else ui->pending_action=SC3K_UI_ACT_RUN_CHEAT;}
        if(hit_rect(button(m,150,140,120,28),x,y))sc3k_ui_dialog_close(ui);
        break;
    case SC3K_DIALOG_NEW_CITY: {
        sc3k_new_city_config_t *c=&ui->new_city_draft;
        for(int i=0;i<7;i++)if(hit_rect(button(m,180,45+i*36,160,28),x,y)){
            switch(i){case 0:c->map_size=c->map_size>=256?64:(uint16_t)(c->map_size+64);break;case 1:c->terrain_style=(uint8_t)((c->terrain_style+1)%3);break;case 2:c->water_style=(uint8_t)((c->water_style+1)%5);break;case 3:c->tree_density=c->tree_density==0?25:c->tree_density==25?50:c->tree_density==50?80:0;break;case 4:c->difficulty=(uint8_t)((c->difficulty+1)%3);break;case 5:c->start_year=c->start_year==1900?1950:c->start_year==1950?2000:1900;break;default:c->seed=c->seed*1664525u+1013904223u;break;}return true;}
        for(int i=0;i<2;i++)if(hit_rect(button(m,180,310+i*36,300,28),x,y))ui->new_city_text_field=(uint8_t)(i+1);
        if(hit_rect(button(m,500,390,140,28),x,y)&&mutable(ui)){ui->pending_action=SC3K_UI_ACT_NEW_CITY;sc3k_ui_dialog_close(ui);}break; }
    case SC3K_DIALOG_JUKEBOX: {
        for(int i=0;i<3;i++)if(hit_rect(button(m,16+i*134,340,120,28),x,y)){ui->tod_cycle_enabled=false;ui->time_of_day=(uint8_t)i;ui->tod_phase=(float)i;sc3k_ui_push_sfx(ui,SC3K_SFX_CLICK);return true;}
        if(hit_rect(button(m,418,340,120,28),x,y)){ui->tod_cycle_enabled=!ui->tod_cycle_enabled;sc3k_ui_push_sfx(ui,SC3K_SFX_CLICK);return true;}
        for(int i=0;i<3;i++)if(hit_rect(button(m,16+i*130,90,120,28),x,y)){ui->pending_action=(sc3k_ui_action_kind_t[]){SC3K_UI_ACT_JUKEBOX_PREV,SC3K_UI_ACT_JUKEBOX_NEXT,SC3K_UI_ACT_JUKEBOX_SHUFFLE}[i];return true;}
        bool music=false,sfx=false;uint8_t mv=0,sv=0;sc3k_audio_bank_get_volumes(ui->audio_bank,&music,&mv,&sfx,&sv);
        for(int i=0;i<2;i++)for(int j=0;j<3;j++)if(hit_rect(button(m,180+j*110,150+i*45,100,28),x,y)){bool *on=i?&sfx:&music;uint8_t *v=i?&sv:&mv;if(j==0)*on=!*on;else if(j==1)*v=*v<10?0:(uint8_t)(*v-10);else *v=*v>90?100:(uint8_t)(*v+10);sc3k_audio_bank_set_volumes(ui->audio_bank,music,mv,sfx,sv);return true;}
        for(int i=0;i<4;i++)if(hit_rect(button(m,16+i*155,280,145,28),x,y)){if(ui->net_multiplayer){snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"TILESET FIXED TO ALL IN MULTIPLAYER");return true;}ui->building_tileset=(uint8_t)i;}
        break; }
    case SC3K_DIALOG_PETITION:
        if(e && e->petition.active) for(int i=0;i<2;i++)
            if(hit_rect(button(m,20+i*180,255,160,28),x,y)) {
                if(ui->net_multiplayer){queue_ext(ui,(sc3k_net_sim_ext_act_t){.op=SC3K_EXT_ACT_PETITION,.arg0=(uint8_t)(i==0)});return true;}
                if(meta) {
                    bool ok=sc3k_sim_ext_resolve_petition(e,meta,i==0);
                    if(!ok && i==0 && e->petition.cost_approve>0 && meta->players[0].treasury_simoleons<e->petition.cost_approve)
                        snprintf(ui->dialog_status_msg,sizeof(ui->dialog_status_msg),"INSUFFICIENT FUNDS");
                    else if(ok)ui->dialog_status_msg[0]=0;
                    if(e->last_sfx_kind){sc3k_ui_push_sfx(ui,e->last_sfx_kind);e->last_sfx_kind=0;}
                }
                return true;
            }
        break;
    case SC3K_DIALOG_NONE: break;
    }
    return true;
}
static double series_value(const sc3k_history_point_t *p,int i) { switch(i){case 0:return (double)p->pop;case 1:return (double)p->treasury;case 2:return ((double)p->demand_r+p->demand_c+p->demand_i)/3;case 3:return ((double)p->pollution+p->crime)/2;case 4:return ((double)p->eq+p->le)/2;default:return ((double)p->power_pct+p->water_pct)/2;} }
void sc3k_ui_dialog_render(uint32_t *fb,int fw,int fh,const sc3k_city_state_t *city,const sc3k_ui_state_t *ui) {
    (void)city; if(!fb||!ui||ui->active_dialog<=SC3K_DIALOG_NONE||ui->active_dialog>SC3K_DIALOG_CHEAT||fw<=0||fh<=0)return;
    hover_x=ui->dialog_hover_x;hover_y=ui->dialog_hover_y;has_hover=ui->dialog_has_hover;
    rect_t m=modal_rect_ui(ui,fw,fh); bevel_box(fb,fw,fh,m,BG);
    rect_t bar=button(m,3,3,674,23);
    for(int y=0;y<bar.h;y++){int delta=bar.h>1?12-24*y/(bar.h-1):0;uint32_t color=0xff000000u;for(int shift=0;shift<24;shift+=8){int v=(int)((BAR>>shift)&255u)+delta;if(v<0)v=0;if(v>255)v=255;color|=(uint32_t)v<<shift;}fill_rect(fb,fw,fh,(rect_t){bar.x,bar.y+y,bar.w,1},color);}
    fill_rect(fb,fw,fh,button(m,8,29,664,1),DARK);
    draw_text_clip(fb,fw,fh,button(m,10,11,0,0).x,button(m,10,11,0,0).y,titles[ui->active_dialog],LIGHT,button(m,648,0,0,0).x); draw_button(fb,fw,fh,button(m,652,4,24,20),"X",false);
    const sc3k_sim_ext_t *e=ui->sim_ext; const sc3k_world_meta_t *meta=ui->world_meta; char buf[256];
    switch(ui->active_dialog) {
    case SC3K_DIALOG_BUDGET: {
        const sc3k_tax_matrix_t *t=meta?&meta->players[0].taxes:NULL; const int vals[]={t?t->res_low:0,t?t->com_svc_low:0,t?t->ind_agri:0};
        for(int i=0;i<9;i++){ int y=45+i*29; const char *name=i<3?(const char *const[]){"RES TAX","COM TAX","IND TAX"}[i]:depts[i-3]; draw_text(fb,fw,fh,button(m,16,y+7,0,0).x,button(m,16,y+7,0,0).y,name,INK); draw_button(fb,fw,fh,button(m,180,y,28,21),"-",false); draw_button(fb,fw,fh,button(m,254,y,28,21),"+",false); snprintf(buf,sizeof(buf),"%d%%",i<3?vals[i]:e?e->dept_funding[i-3]:0);draw_text(fb,fw,fh,button(m,215,y+7,0,0).x,button(m,215,y+7,0,0).y,buf,INK); }
        draw_text(fb,fw,fh,button(m,340,50,0,0).x,button(m,340,50,0,0).y,"MONTHLY SUMMARY",INK);
        int64_t tax=ui->city_info.monthly_tax_income;
        snprintf(buf,sizeof(buf),"TAXES: %" PRId64,tax);draw_text(fb,fw,fh,button(m,340,80,0,0).x,button(m,340,80,0,0).y,buf,INK);
        snprintf(buf,sizeof(buf),"ORDINANCES: %" PRId64,e?e->last_ord_net:0);draw_text(fb,fw,fh,button(m,340,110,0,0).x,button(m,340,110,0,0).y,buf,INK);
        snprintf(buf,sizeof(buf),"DEALS: %" PRId64,e?e->last_deal_net:0);draw_text(fb,fw,fh,button(m,340,140,0,0).x,button(m,340,140,0,0).y,buf,INK);
        snprintf(buf,sizeof(buf),"LOANS: %" PRId64,e?e->last_loan_cost:0);draw_text(fb,fw,fh,button(m,340,170,0,0).x,button(m,340,170,0,0).y,buf,INK);
        snprintf(buf,sizeof(buf),"TREASURY: %" PRId64,meta?meta->players[0].treasury_simoleons:0);draw_text(fb,fw,fh,button(m,340,200,0,0).x,button(m,340,200,0,0).y,buf,INK);
        __int128 net=(__int128)tax+(e?(__int128)e->last_ord_net+e->last_deal_net-e->last_loan_cost:0)-ui->city_info.monthly_dept_expense;
        int64_t net_mo=net>INT64_MAX?INT64_MAX:net<INT64_MIN?INT64_MIN:(int64_t)net;
        snprintf(buf,sizeof(buf),"DEPT EXPENSE: %" PRId64,ui->city_info.monthly_dept_expense);draw_text(fb,fw,fh,button(m,340,225,0,0).x,button(m,340,225,0,0).y,buf,INK);
        snprintf(buf,sizeof(buf),"NET/MO: %" PRId64,net_mo);if(net_mo>=0)snprintf(buf,sizeof(buf),"NET/MO: +%" PRId64,net_mo);draw_text(fb,fw,fh,button(m,340,248,0,0).x,button(m,340,248,0,0).y,buf,net_mo>=0?0xff167030u:0xffb02020u);
        draw_button(fb,fw,fh,button(m,340,280,130,24),"ORDINANCES",false);draw_button(fb,fw,fh,button(m,480,280,150,24),"LOANS / DEALS",false);break; }
    case SC3K_DIALOG_CHARTS: {
        static const uint32_t colors[]={0xff3040e0u,0xff209020u,0xffe08020u,0xff902090u,0xff20a0c0u,0xffd04040u};
        for(int i=0;i<6;i++)draw_button(fb,fw,fh,button(m,16+i*106,45,100,22),series[i],(ui->chart_series_mask&(1u<<i))!=0);
        rect_t g=button(m,20,85,640,330);fill_rect(fb,fw,fh,g,0xfff0f0f0u);
        size_t count=e?e->history_count:0;if(count>SC3K_HISTORY_MONTHS)count=SC3K_HISTORY_MONTHS;
        if(g.w>1 && g.h>1 && count>1)for(int s=0;s<6;s++)if(ui->chart_series_mask&(1u<<s)) { double lo=series_value(&e->history[(e->history_head+SC3K_HISTORY_MONTHS-count)%SC3K_HISTORY_MONTHS],s),hi=lo;
            for(size_t i=1;i<count;i++){double v=series_value(&e->history[(e->history_head+SC3K_HISTORY_MONTHS-count+i)%SC3K_HISTORY_MONTHS],s);if(v<lo)lo=v;if(v>hi)hi=v;}
            int px=g.x,py=g.y+g.h-1;for(size_t i=0;i<count;i++){double v=series_value(&e->history[(e->history_head+SC3K_HISTORY_MONTHS-count+i)%SC3K_HISTORY_MONTHS],s);int x=g.x+(int)(i*(size_t)(g.w-1)/(count-1));int y=g.y+g.h-1-(hi>lo?(int)((v-lo)/(hi-lo)*(g.h-1)):0);if(i)draw_line(fb,fw,fh,px,py,x,y,colors[s]);px=x;py=y;}
        }break; }
    case SC3K_DIALOG_DATAMAPS:
        for(int i=0;i<13;i++)draw_button(fb,fw,fh,button(m,16+(i%3)*205,45+(i/3)*36,195,26),maps[i],i?((ui->viewports[0].overlay_mask&mapbits[i])!=0):!(ui->viewports[0].overlay_mask&(SC3K_OVERLAY_TRAFFIC|SC3K_OVERLAY_LAND_VALUE|SC3K_OVERLAY_POLLUTION|SC3K_OVERLAY_CRIME|SC3K_OVERLAY_POWER_GRID|SC3K_OVERLAY_WATER_GRID|SC3K_OVERLAY_UNDERGROUND|SC3K_OVERLAY_FIRE_HAZARD|SC3K_OVERLAY_AURA|SC3K_OVERLAY_CONTOURS|SC3K_OVERLAY_DISTRICTS|SC3K_OVERLAY_BORDERS)));
        draw_text(fb,fw,fh,button(m,16,250,0,0).x,button(m,16,250,0,0).y,"LOW",INK);for(int i=0;i<256;i++)fill_rect(fb,fw,fh,button(m,50+i,245,1,16),0xff000000u|((uint32_t)(255-i)<<16)|(uint32_t)i);draw_text(fb,fw,fh,button(m,315,250,0,0).x,button(m,315,250,0,0).y,"HIGH",INK);break;
    case SC3K_DIALOG_ADVISORS:
        for(int i=0;i<7;i++){snprintf(buf,sizeof(buf),"ADVISOR %d",i+1);draw_button(fb,fw,fh,button(m,16+i*91,45,86,22),buf,ui->dialog_tab==i);}
        if(e && ui->dialog_tab>=0 && ui->dialog_tab<7){const sc3k_advisor_msg_t *a=&e->advisors[ui->dialog_tab];if(!retail_portrait(fb,fw,fh,m,ui,ui->dialog_tab,a->severity,e->aura))portrait(fb,fw,fh,m,ui->dialog_tab,a->severity);draw_text_clip(fb,fw,fh,button(m,92,95,0,0).x,button(m,92,95,0,0).y,a->name,INK,button(m,660,0,0,0).x);draw_text_clip(fb,fw,fh,button(m,92,115,0,0).x,button(m,92,115,0,0).y,a->role,INK,button(m,660,0,0,0).x);draw_text(fb,fw,fh,button(m,92,140,0,0).x,button(m,92,140,0,0).y,a->severity>=2?"CRIT":a->severity==1?"WARN":"OK",INK);draw_text_clip(fb,fw,fh,button(m,92,175,0,0).x,button(m,92,175,0,0).y,a->message,INK,button(m,660,0,0,0).x);draw_text(fb,fw,fh,button(m,20,230,0,0).x,button(m,20,230,0,0).y,"LATEST NEWS:",INK);draw_text_clip(fb,fw,fh,button(m,20,250,0,0).x,button(m,20,250,0,0).y,e->latest_headline,INK,button(m,660,0,0,0).x);}
        draw_button(fb,fw,fh,button(m,480,390,180,26),"GOALS / PETITION",false);break;
    case SC3K_DIALOG_ORDINANCES:
        for(int i=0;i<6;i++){int idx=ui->dialog_scroll+i;if(idx<0||idx>=SC3K_ORDINANCE_COUNT)continue;const sc3k_ordinance_def_t *d=sc3k_sim_ext_get_ordinance_def((unsigned)idx);if(!d)continue;int y=45+i*55;draw_button(fb,fw,fh,button(m,16,y,30,24),e&&(e->ordinances_mask&(1u<<idx))?"X":" ",false);snprintf(buf,sizeof(buf),"%s  %d / 1K",d->name,(int)d->cost_per_1k);draw_text_clip(fb,fw,fh,button(m,55,y+3,0,0).x,button(m,55,y+3,0,0).y,buf,INK,button(m,664,0,0,0).x);draw_text_clip(fb,fw,fh,button(m,55,y+18,0,0).x,button(m,55,y+18,0,0).y,d->desc,INK,button(m,664,0,0,0).x);}
        draw_button(fb,fw,fh,button(m,16,390,80,24),"UP",false);draw_button(fb,fw,fh,button(m,104,390,80,24),"DOWN",false);break;
    case SC3K_DIALOG_LOANS_DEALS:
        if(e)for(int i=0;i<SC3K_BUSINESS_DEAL_COUNT;i++){const sc3k_business_deal_def_t *d=sc3k_sim_ext_get_business_deal_def((unsigned)i);snprintf(buf,sizeof(buf),"[%c] %s +$%d/mo",e->business_deals_mask&(1u<<i)?'X':' ',d->name,(int)d->monthly_income);draw_button(fb,fw,fh,button(m,345,250+i*32,310,26),buf,false);}
        for(int i=0;i<3;i++)draw_button(fb,fw,fh,button(m,16+i*150,45,140,24),(const char *const[]){"BORROW 10K","BORROW 25K","BORROW 50K"}[i],false);
        if(e){for(int i=0;i<SC3K_MAX_LOANS;i++)if(e->loans[i].active){snprintf(buf,sizeof(buf),"LOAN %d: %d LEFT, %d/MO, %u MONTHS",i+1,e->loans[i].remaining,e->loans[i].monthly_payment,e->loans[i].months_left);draw_text_clip(fb,fw,fh,button(m,16,98+i*35,0,0).x,button(m,16,98+i*35,0,0).y,buf,INK,button(m,420,0,0,0).x);draw_button(fb,fw,fh,button(m,430,90+i*35,80,24),"REPAY",false);}for(int i=0;i<3;i++){draw_text(fb,fw,fh,button(m,16,268+i*35,0,0).x,button(m,16,268+i*35,0,0).y,(const char *const[]){"POWER","WATER","GARBAGE"}[i],INK);draw_button(fb,fw,fh,button(m,220,260+i*35,100,24),e->deals[i].mode==1?"BUY":e->deals[i].mode==2?"SELL":"OFF",false);}}break;
    case SC3K_DIALOG_LANDMARKS:
        for(int i=0;i<3;i++)draw_button(fb,fw,fh,button(m,16+i*190,45,180,24),(const char *const[]){"UNLOCKED REWARDS","RETAIL LANDMARKS","CUSTOM (.BLD)"}[i],ui->dialog_tab==i);
        if(ui->dialog_tab==2){
            size_t count=sc3k_assets_custom_bld_count(ui->assets);
            if(!count)draw_text(fb,fw,fh,button(m,16,80,0,0).x,button(m,16,80,0,0).y,"NO .BLD FILES FOUND",INK);
            for(int i=0;i<10;i++){int idx=ui->dialog_scroll+i;char name[64],author[48];if(!sc3k_assets_custom_bld_info(ui->assets,(size_t)idx,NULL,name,sizeof(name),author,sizeof(author)))continue;snprintf(buf,sizeof(buf),"%s - %s",name,author);draw_button(fb,fw,fh,button(m,16,80+i*28,420,24),buf,ui->dialog_selected==idx);}
        }else for(int i=0;i<6;i++){const char *name=NULL;bool unlocked=true;sc3k_reward_info_t r;int idx=ui->dialog_scroll+i;if(ui->dialog_tab){if(!sc3k_assets_landmark_info(ui->assets,(size_t)idx,NULL,&name,NULL,NULL,NULL))continue;}else{if(!sc3k_sim_ext_get_reward_info(e,(unsigned)idx,&r))continue;name=r.name;unlocked=r.unlocked;}snprintf(buf,sizeof(buf),"%s%s",name?name:"",unlocked?"":" (LOCKED)");draw_button(fb,fw,fh,button(m,16,80+i*36,420,28),buf,ui->dialog_selected==idx);}
        landmark_preview(fb,fw,fh,m,ui,e);
        {uint16_t occ;if(landmark_selected_occ(ui,e,&occ))draw_button(fb,fw,fh,button(m,456,280,192,26),"PLACE",false);}
        draw_button(fb,fw,fh,button(m,16,390,80,24),"UP",false);draw_button(fb,fw,fh,button(m,104,390,80,24),"DOWN",false);break;
    case SC3K_DIALOG_DISASTERS:
        for(int i=0;i<9;i++)draw_button(fb,fw,fh,button(m,16+(i%3)*205,45+(i/3)*38,195,28),(const char *const[]){"FIRE","TORNADO","EARTHQUAKE","RIOT","UFO","TOXIC CLOUD","WHIRLPOOL","SPACE JUNK","LOCUSTS"}[i],false);
        for(int i=0;i<4;i++)draw_button(fb,fw,fh,button(m,16+i*155,185,145,28),(const char *const[]){"FIRE DISPATCH","POLICE DISPATCH","CLEAR DISPATCH","AUTO DISASTERS"}[i],i==3&&e&&e->auto_disasters);
        break;
    case SC3K_DIALOG_FILES_LOAD:
        for(int i=0;i<5;i++)draw_button(fb,fw,fh,button(m,16+i*125,45,120,24),(const char *const[]){"SAVES","CITIES","STARTER","SCENARIO","TERRAINS"}[i],ui->dialog_tab==i);
        for(int i=0;i<8;i++){const sc3k_city_entry_t *entry=catalog_entry(ui,ui->dialog_scroll+i);if(entry)draw_button(fb,fw,fh,button(m,16,80+i*36,600,28),entry->name,ui->dialog_selected==ui->dialog_scroll+i);}
        draw_button(fb,fw,fh,button(m,16,390,80,24),"UP",false);draw_button(fb,fw,fh,button(m,104,390,80,24),"DOWN",false);draw_button(fb,fw,fh,button(m,500,390,116,24),"LOAD",false);break;
    case SC3K_DIALOG_FILES_SAVE:
        snprintf(buf,sizeof(buf),"%s_",ui->save_name_buf);draw_button(fb,fw,fh,button(m,16,80,600,28),buf,true);draw_button(fb,fw,fh,button(m,16,140,120,28),"SAVE",false);draw_button(fb,fw,fh,button(m,150,140,120,28),"CANCEL",false);
        draw_button(fb,fw,fh,button(m,16,185,290,26),ui->save_retail_compat?"FORMAT: RETAIL SC3K COMPAT":"FORMAT: NATIVE (LOSSLESS)",ui->save_retail_compat);break;
    case SC3K_DIALOG_CHEAT:
        snprintf(buf,sizeof(buf),"%s_",ui->cheat_buf);draw_button(fb,fw,fh,button(m,16,80,600,28),buf,true);
        draw_text_clip(fb,fw,fh,button(m,16,120,0,0).x,button(m,16,120,0,0).y,"CODES: CALL COUSIN VINNIE, I AM WEAK, ZYXWVU, NERDZ ROOL, UFO SWARM...",INK,button(m,664,0,0,0).x);
        draw_button(fb,fw,fh,button(m,16,140,120,28),"RUN",false);draw_button(fb,fw,fh,button(m,150,140,120,28),"CANCEL",false);break;
    case SC3K_DIALOG_NEW_CITY: {
        const sc3k_new_city_config_t *c=&ui->new_city_draft;
        const char *labels[]={"SIZE","TERRAIN","WATER","TREES","DIFFICULTY","START YEAR","SEED"};
        for(int i=0;i<7;i++){draw_text(fb,fw,fh,button(m,16,55+i*36,0,0).x,button(m,16,55+i*36,0,0).y,labels[i],INK);switch(i){case 0:snprintf(buf,sizeof(buf),"%u",c->map_size);break;case 1:snprintf(buf,sizeof(buf),"%s",(const char *const[]){"FLAT","HILLS","MTNS"}[c->terrain_style%3]);break;case 2:snprintf(buf,sizeof(buf),"%s",(const char *const[]){"NONE","RIVER","COAST","ISLAND","LAKE"}[c->water_style%5]);break;case 3:snprintf(buf,sizeof(buf),"%u%%",c->tree_density);break;case 4:snprintf(buf,sizeof(buf),"%s",(const char *const[]){"EASY","MED","HARD"}[c->difficulty%3]);break;case 5:snprintf(buf,sizeof(buf),"%u",c->start_year);break;default:snprintf(buf,sizeof(buf),"RAND SEED: %u",c->seed);break;}draw_button(fb,fw,fh,button(m,180,45+i*36,160,28),buf,false);}
        for(int i=0;i<2;i++){draw_text(fb,fw,fh,button(m,16,320+i*36,0,0).x,button(m,16,320+i*36,0,0).y,i?"MAYOR NAME":"CITY NAME",INK);snprintf(buf,sizeof(buf),"%s%s",i?c->mayor_name:c->city_name,ui->new_city_text_field==i+1?"_":"");draw_button(fb,fw,fh,button(m,180,310+i*36,300,28),buf,ui->new_city_text_field==i+1);}draw_button(fb,fw,fh,button(m,500,390,140,28),"CREATE CITY",false);break; }
    case SC3K_DIALOG_JUKEBOX: {
        const char *track=sc3k_audio_bank_track_name(ui->audio_bank,sc3k_audio_bank_track_index(ui->audio_bank));snprintf(buf,sizeof(buf),"TRACK: %s",track?track:"NONE");draw_text_clip(fb,fw,fh,button(m,16,55,0,0).x,button(m,16,55,0,0).y,buf,INK,button(m,664,0,0,0).x);
        for(int i=0;i<3;i++)draw_button(fb,fw,fh,button(m,16+i*130,90,120,28),(const char *const[]){"PREV","NEXT","SHUFFLE"}[i],i==2&&sc3k_audio_bank_get_shuffle(ui->audio_bank));
        bool music=false,sfx=false;uint8_t mv=0,sv=0;sc3k_audio_bank_get_volumes(ui->audio_bank,&music,&mv,&sfx,&sv);
        for(int i=0;i<2;i++){snprintf(buf,sizeof(buf),"%s %u%%",i?"SFX":"MUSIC",i?sv:mv);draw_text(fb,fw,fh,button(m,16,160+i*45,0,0).x,button(m,16,160+i*45,0,0).y,buf,INK);for(int j=0;j<3;j++)draw_button(fb,fw,fh,button(m,180+j*110,150+i*45,100,28),j==0?((i?sfx:music)?"ON":"MUTE"):j==1?"-":"+",j==0&&(i?sfx:music));}
        uint8_t active_tileset=ui->net_multiplayer?0u:ui->building_tileset;
        for(int i=0;i<4;i++)draw_button(fb,fw,fh,button(m,16+i*155,280,145,28),(const char *const[]){"ALL","AMERICAN","EUROPEAN","ASIAN"}[i],active_tileset==i);
        for(int i=0;i<3;i++)draw_button(fb,fw,fh,button(m,16+i*134,340,120,28),(const char *const[]){"DAY","DUSK","NIGHT"}[i],!ui->tod_cycle_enabled&&ui->time_of_day==i);
        draw_button(fb,fw,fh,button(m,418,340,120,28),"CYCLE",ui->tod_cycle_enabled);
        break; }
    case SC3K_DIALOG_PETITION: {
        int right=button(m,660,0,0,0).x;
        draw_text(fb,fw,fh,button(m,20,40,0,0).x,button(m,20,40,0,0).y,"SCENARIO GOALS",INK);
        if(e && e->scenario.active) {
            const sc3k_scenario_goal_t *s=&e->scenario;
            uint32_t elapsed=meta && meta->current_month_index>=s->start_month?(uint32_t)meta->current_month_index-s->start_month:0;
            unsigned remaining=elapsed<s->time_limit_months?s->time_limit_months-elapsed:0;
            draw_text_clip(fb,fw,fh,button(m,20,58,0,0).x,button(m,20,58,0,0).y,s->title,INK,right);
            draw_text_clip(fb,fw,fh,button(m,20,76,0,0).x,button(m,20,76,0,0).y,s->objective,INK,right);
            snprintf(buf,sizeof(buf),"MONTHS REMAINING: %u",remaining);
            draw_text(fb,fw,fh,button(m,20,96,0,0).x,button(m,20,96,0,0).y,buf,INK);
            uint32_t color=s->status==1?0xff167030u:s->status==2?0xffb02020u:INK;
            draw_text(fb,fw,fh,button(m,400,96,0,0).x,button(m,400,96,0,0).y,s->status==1?"VICTORY!":s->status==2?"FAILED":"IN PROGRESS",color);
        } else draw_text(fb,fw,fh,button(m,20,65,0,0).x,button(m,20,65,0,0).y,"FREE PLAY MODE",INK);
        draw_text(fb,fw,fh,button(m,20,148,0,0).x,button(m,20,148,0,0).y,"CITIZEN PETITION",INK);
        if(e && e->petition.active) {
            draw_text_clip(fb,fw,fh,button(m,20,168,0,0).x,button(m,20,168,0,0).y,e->petition.petitioner,INK,right);
            draw_text_clip(fb,fw,fh,button(m,20,186,0,0).x,button(m,20,186,0,0).y,e->petition.title,INK,right);
            draw_text_clip(fb,fw,fh,button(m,20,204,0,0).x,button(m,20,204,0,0).y,e->petition.message,INK,right);
            if(e->petition.cost_approve){snprintf(buf,sizeof(buf),"COST: %" PRId32,e->petition.cost_approve);draw_text(fb,fw,fh,button(m,20,226,0,0).x,button(m,20,226,0,0).y,buf,INK);}
            draw_button(fb,fw,fh,button(m,20,255,160,28),"APPROVE",false);
            draw_button(fb,fw,fh,button(m,200,255,160,28),"DENY",false);
        } else draw_text(fb,fw,fh,button(m,20,174,0,0).x,button(m,20,174,0,0).y,"NO ACTIVE CITIZEN PETITIONS",INK);
        draw_text(fb,fw,fh,button(m,20,310,0,0).x,button(m,20,310,0,0).y,"TUTORIAL CHECKLIST",INK);
        if(e && e->tutorial_active) {
            static const char *steps[]={"Build a road","Zone Residential/Commercial/Industrial","Build a power plant","Lay underground water pipe","Open Budget dialog (B)","Advance one full month"};
            for(int i=0;i<6;i++){snprintf(buf,sizeof(buf),"[%c] %s",e->tutorial_mask&(1u<<i)?'X':' ',steps[i]);draw_text_clip(fb,fw,fh,button(m,20,328+i*15,0,0).x,button(m,20,328+i*15,0,0).y,buf,INK,right);}
        } else draw_text(fb,fw,fh,button(m,20,335,0,0).x,button(m,20,335,0,0).y,"Press V anytime to review petitions & goals",INK);
        break; }
    case SC3K_DIALOG_NONE: break;
    }
    draw_text_clip(fb,fw,fh,button(m,16,440,0,0).x,button(m,16,440,0,0).y,ui->dialog_status_msg,INK,button(m,664,0,0,0).x);
}
