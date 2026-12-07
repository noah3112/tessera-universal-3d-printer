#include "universal_3d_printer.h"
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <algorithm>
#include <string>
#include <cctype>

namespace esphome::universal_3d_printer {
using tessera::Font;
namespace ui = tessera::ui;
static std::string state(JsonObjectConst e) { return e["state"] | ""; }
static bool missing(const std::string &s) { return s.empty() || s=="unknown" || s=="unavailable"; }
static float num(JsonObjectConst e) {
  std::string s=state(e); char *end=nullptr;
  float v=strtof(s.c_str(),&end);
  return end!=s.c_str() && *end==0 && std::isfinite(v) ? v : NAN;
}
static std::string unit(JsonObjectConst e) { return e["attributes"]["unit_of_measurement"] | ""; }
static std::string fmt(float v,const char *suffix,int decimals=0) {
  if(!std::isfinite(v)) return "-";
  char b[48]; snprintf(b,sizeof(b),"%.*f%s",decimals,v,suffix); std::string t=b; std::replace(t.begin(),t.end(),'.',','); return t;
}
static float watts(JsonObjectConst e) {
  float v=num(e); auto u=unit(e);
  if(u=="kW") return v*1000;
  return u=="W" ? v : NAN;
}
static std::string duration(JsonObjectConst e) {
  float v=num(e); auto u=unit(e);
  if(!std::isfinite(v)||v<0) return "-";
  if(u=="s") v/=60; else if(u=="h") v*=60; else if(u!="min") return "-";
  if(v>10000000) return "-";
  long m=static_cast<long>(ceilf(v)); char b[32];
  if(m>=60) snprintf(b,sizeof(b),"%ldh %02ldm",m/60,m%60); else snprintf(b,sizeof(b),"%ld min",m);
  return b;
}
struct Reading {
  std::string status="-",progress="-",remaining="-",power="-",energy="-",layer="-",bed="-",nozzle[4];
  bool reachable=false,active=false,printing=false,paused=false;
  bool configured[4]{}; std::string eta="-",light;
  float pct=NAN;
  void parse(JsonObjectConst d) {
    auto es=d["entities"].as<JsonObjectConst>();
    auto s=state(es["status"]); std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c){return std::tolower(c);});
    auto online=state(es["online"]), supply=state(es["supply"]);
    reachable=supply!="off" && online!="off" && !missing(s) && s!="offline" && s!="off";
    printing=reachable && (s=="printing"||s=="running"||s=="druckt"); paused=reachable && (s=="paused"||s=="pause"||s=="printing_paused"||s=="printing_pause");
    active=reachable && (s=="printing"||s=="running"||s=="paused"||s=="pause"||s=="printing_paused"||s=="preparing"||s=="prepare"||s=="processing"||s=="druckt"||s=="printing_pause");
    if(supply=="off") status="Aus";
    else if(!reachable) status="Offline";
    else if(s=="printing"||s=="running"||s=="druckt") status="Druckt";
    else if(s=="paused"||s=="pause"||s=="printing_paused"||s=="printing_pause") status="Pause";
    else if(s=="finished"||s=="finish"||s=="completed"||s=="complete"||s=="done") status="Fertig";
    else if(s=="idle"||s=="ready"||s=="standby") status="Bereit";
    else if(s=="error"||s=="failed"||s=="failure") status="Fehler";
    else if(s=="preparing"||s=="prepare"||s=="processing") status="Vorbereitung";
    else status=s;
    pct=active?num(es["progress"]):NAN;
    if(std::isfinite(pct)) pct=std::max(0.f,std::min(100.f,pct));
    progress=fmt(pct," %");
    eta="-"; auto rem=es["remaining"].as<JsonObjectConst>(); float seconds=num(rem); auto ru=unit(rem); if(ru=="min") seconds*=60; else if(ru=="h") seconds*=3600; else if(ru!="s") seconds=NAN; if(printing && std::isfinite(seconds) && seconds>=0 && seconds<31536000 && tessera::epoch()) eta=tessera::clock_text(tessera::epoch()+static_cast<uint32_t>(seconds));
    light=state(es["light"]);
    remaining=active?duration(es["remaining"]):"-";
    power=fmt(watts(es["power"])," W");
    auto energy_entity=es["energy"].as<JsonObjectConst>();
    auto eu=unit(energy_entity); float en=num(energy_entity);
    energy=eu=="Wh"?fmt(en/1000," kWh",2):eu=="kWh"?fmt(en," kWh",2):"-";
    bed=reachable?fmt(num(es["bed"]),"°C"):"-";
    layer=reachable?state(es["layer"]):"-"; if(missing(layer)) layer="-"; auto total=state(es["total_layers"]); if(layer!="-"&&!missing(total)) layer+=" / "+total;
    for(int i=0;i<4;i++){char k[12];snprintf(k,sizeof(k),"nozzle%d",i+1);configured[i]=!es[k].isNull();nozzle[i]=reachable?fmt(num(es[k]),"°C"):"-";}
  }
};
using tessera::Tone;
static void put(lv_obj_t *o,int x,int y,int w,int h){lv_obj_set_pos(o,x,y);lv_obj_set_size(o,std::max(1,w),std::max(1,h));}
static void show(lv_obj_t *o,bool b){if(b)lv_obj_remove_flag(o,LV_OBJ_FLAG_HIDDEN);else lv_obj_add_flag(o,LV_OBJ_FLAG_HIDDEN);}
static Tone tone(const Reading&r){return r.status=="Fehler"?Tone::ALERT:r.paused||r.status=="Vorbereitung"?Tone::BUSY:r.printing?Tone::ACCENT:r.status=="Fertig"||r.status=="Bereit"?Tone::GOOD:Tone::NORMAL;}
static void label(lv_obj_t *o,const std::string &s,Font f,int x,int y,int w,int h){ui::set_font(o,f);ui::set_text(o,s);ui::set_color(o,theme::INK);put(o,x,y,w,h);}
struct Bar {
 lv_obj_t *track{},*fill{};
 void make(lv_obj_t*p){track=ui::block(p,theme::TRACK);fill=ui::block(track,theme::ACCENT);}
 void draw(float pct,int x,int y,int w,int h){put(track,x,y,w,h);lv_obj_set_style_radius(track,h/2,0);ui::set_fill(track,Tone::NORMAL,theme::TRACK);bool ok=std::isfinite(pct)&&pct>0;show(fill,ok);if(ok){put(fill,0,0,std::max(1,int(w*pct/100)),h);lv_obj_set_style_radius(fill,h/2,0);ui::set_fill(fill,Tone::ACCENT,theme::ACCENT);}}
};
struct Metric {
 lv_obj_t *bg{},*caption{},*value{};
 void make(lv_obj_t*p){bg=ui::block(p,theme::TRACK);caption=ui::label(bg,Font::BODY,theme::MUTED);value=ui::label(bg,Font::TITLE,theme::INK);lv_label_set_long_mode(value,LV_LABEL_LONG_DOT);}
 void draw(const std::string&k,const std::string&v,int x,int y,int w,int h){put(bg,x,y,w,h);ui::set_fill(bg,Tone::NORMAL,theme::TRACK);lv_obj_set_style_radius(bg,ui::px(8),0);int p=ui::px(5);Font f=Font::HEADLINE;for(Font candidate:{Font::HEADLINE,Font::TITLE,Font::BODY}){f=candidate;if(ui::text_width(v,f)<=w-2*p&&ui::line_height(f)+ui::line_height(Font::BODY)<=h-2*p)break;}int a=ui::line_height(Font::BODY),b=ui::line_height(f);int top=std::max(0,(h-a-b)/2);label(caption,k,Font::BODY,p,top,w-2*p,a);ui::set_color(caption,theme::MUTED);label(value,v,f,p,top+a,w-2*p,b);}
};
static constexpr uint32_t PRINTER_ICON=0xF042B;
static void ink(lv_obj_t*o,Tone t){ui::set_tone(o,t,theme::INK);}
static void line(lv_obj_t*o,const std::string&s,Font f,int x,int y,int w,int h,Tone t=Tone::NORMAL){label(o,s,f,x,y,w,h);ink(o,t);}
struct Controls {std::string pause,resume,stop,light;};
static Controls controls;
class PrinterTile:public tessera::Tile {
 public:
 explicit PrinterTile(Universal3DPrinter*p):plugin(p){}
 void create(const tessera::TileContext&c) override {
   name=c.name; if(name.empty())name="3D Drucker";tile=c.tile;w=c.width;h=c.height;
   keys.pause=c.options["pause"]|"";keys.resume=c.options["resume"]|"";keys.stop=c.options["stop"]|"";keys.light=c.options["light"]|"";
   surface=ui::block(c.parent,theme::TRACK);lv_obj_move_background(surface);
   for(auto &o:ls){o=ui::label(c.parent,Font::BODY,theme::INK);lv_label_set_long_mode(o,LV_LABEL_LONG_DOT);}bar.make(c.parent);symbol=ui::label(c.parent,Font::ICON,theme::INK);dot=ui::block(c.parent,theme::MUTED);draw();
 }
 void on_state(JsonObjectConst d) override{r.parse(d);draw();}
 void on_theme() override{draw();}
 void on_tap() override{controls=keys;tessera::open_card(plugin->plugin_id(),"details","",tile,name.c_str());}
 private:
 void draw(){
   uint32_t bg=0x303740,fg=0xD4DBE4;
   if(r.printing){bg=0x174A36;fg=0x8EF0AE;}
   else if(r.paused||r.status=="Vorbereitung"){bg=0x59401D;fg=0xFFDC87;}
   else if(r.status=="Fehler"){bg=0x702C32;fg=0xFFC0C0;}
   else if(r.status=="Bereit"){bg=0x244764;fg=0xA8D9FF;}
   else if(r.status=="Fertig"){bg=0x225341;fg=0xA5F0BE;}
   else if(r.status=="Offline"){bg=0x493E34;fg=0xF0CC9C;}
   put(surface,0,0,w,h);lv_obj_set_style_radius(surface,ui::px(10),0);
   lv_obj_set_style_bg_color(surface,lv_color_hex(bg),0);lv_obj_set_style_bg_opa(surface,LV_OPA_COVER,0);
   int p=ui::px(5),g=ui::px(4),b=ui::line_height(Font::BODY),bh=ui::px(5);
   int ih=ui::line_height(Font::ICON);
   std::string glyph=ui::icon(PRINTER_ICON);
   int iw=std::max(ih,ui::text_width(glyph,Font::ICON))+g;
   int nw=std::max(1,w-2*p-iw-g);
   bool icon_fits=ui::text_width(name,Font::BODY)<=nw;
   if(!icon_fits){iw=0;nw=w-2*p;}
   show(symbol,icon_fits);
   if(icon_fits){line(symbol,glyph,Font::ICON,p,p,iw,ih);lv_obj_set_style_text_color(symbol,lv_color_hex(fg),0);}
   Font f=ui::text_width(name,Font::TITLE)<=nw?Font::TITLE:Font::BODY;
   int nh=std::max(ui::line_height(f),icon_fits?ih:0);
   line(ls[0],name,f,p+iw+(icon_fits?g:0),p+(nh-ui::line_height(f))/2,nw,ui::line_height(f));
   lv_obj_set_style_text_color(ls[0],lv_color_hex(0xFFFFFF),0);
   int sy=p+nh+g,ds=ui::px(7);
   put(dot,p,sy+(b-ds)/2,ds,ds);lv_obj_set_style_radius(dot,ds/2,0);lv_obj_set_style_bg_color(dot,lv_color_hex(fg),0);
   line(ls[1],r.status,Font::BODY,p+ds+g,sy,w-2*p-ds-g,b);lv_obj_set_style_text_color(ls[1],lv_color_hex(fg),0);
   bool progress=r.active&&std::isfinite(r.pct);
   std::string main=progress?r.progress:r.power;
   int top=sy+b+g, bottom=h-p-b;
   Font mf=Font::VALUE;
   for(Font candidate:{Font::VALUE,Font::HEADLINE,Font::TITLE,Font::BODY}){
     mf=candidate;
     if(ui::text_width(main,mf)<=w-2*p&&ui::line_height(mf)<=bottom-top-g-(progress?bh+g:0))break;
   }
   int mh=ui::line_height(mf);
   line(ls[2],main,mf,p,top,w-2*p,mh);lv_obj_set_style_text_color(ls[2],lv_color_hex(fg),0);
   int by=top+mh+g;
   bool room=progress&&by+bh+g<=bottom;
   show(bar.track,room);
   if(room){bar.draw(r.pct,p,by,w-2*p,bh);lv_obj_set_style_bg_color(bar.track,lv_color_hex(0x667380),0);lv_obj_set_style_bg_color(bar.fill,lv_color_hex(fg),0);}
   std::string footer=progress?r.remaining+" · "+r.power:r.energy;
   bool foot=bottom>=top+mh+(room?bh+g:0);
   show(ls[3],foot);
   if(foot){line(ls[3],footer,Font::BODY,p,bottom,w-2*p,b);lv_obj_set_style_text_color(ls[3],lv_color_hex(0xE2E8F0),0);}
 }
 Universal3DPrinter*plugin;Controls keys;std::string name;int tile=-1,w=0,h=0;Reading r;lv_obj_t*ls[4]{},*symbol{},*dot{},*surface{};Bar bar;
};
class Details:public tessera::Card {
 public:
 explicit Details():keys(controls){}
 void open(const tessera::CardContext&c) override{
   w=c.width;h=c.height;
   status=ui::label(c.parent,Font::TITLE,theme::INK);pct=ui::label(c.parent,Font::TITLE,theme::INK);lv_obj_set_style_text_align(pct,LV_TEXT_ALIGN_RIGHT,0);
   bar.make(c.parent);for(auto&m:metrics)m.make(c.parent);
   for(auto &k:buttons)k.make(c.parent);
   for(auto &o:headings)o=ui::label(c.parent,Font::BODY,theme::MUTED);
   for(auto &o:keyicons)o=ui::label(c.parent,Font::ICON,theme::INK);
   note=ui::label(c.parent,Font::BODY,theme::MUTED);draw();
 }
 void on_state(JsonObjectConst d) override{r.parse(d);if(!r.active)armed=0;draw();}
 void on_theme() override{draw();}
 void on_tick(uint32_t epoch) override{if(armed && epoch>=armed){armed=0;draw();}}
 void on_tap() override{
   auto p=tessera::tap_point();int hit=-1;
   for(int i=0;i<3;i++)if(enabled[i]&&p.x>=bx[i]&&p.x<bx[i]+bw[i]&&p.y>=ky&&p.y<ky+kh)hit=i;
   if(hit<0)return;
   bool sent=false;
   if(hit==0){armed=0;sent=tessera::action("button.press",r.paused?keys.resume.c_str():keys.pause.c_str());}
   if(hit==1){if(!armed || !tessera::epoch() || tessera::epoch()>=armed){if(!tessera::epoch())return;armed=tessera::epoch()+5;draw();return;}armed=0;sent=tessera::action("button.press",keys.stop.c_str());}
   if(hit==2){armed=0;sent=tessera::wish(keys.light.c_str(),tessera::Wish::ON_OFF,r.light=="on"?"off":"on");}
   message=sent?"Gesendet":"Nicht gesendet";draw();
 }
 private:
 void draw(){
   int g=ui::px(5),b=ui::line_height(Font::BODY),lh=ui::line_height(Font::HEADLINE),bh=ui::px(8);
   line(status,r.status,Font::TITLE,0,(lh-ui::line_height(Font::TITLE))/2,w*2/3,ui::line_height(Font::TITLE),tone(r));
   line(pct,r.active?r.progress:"",Font::HEADLINE,w*2/3,0,w-w*2/3,lh,Tone::ACCENT);
   bool progress=r.active&&std::isfinite(r.pct);
   show(bar.track,progress);if(progress)bar.draw(r.pct,0,lh+g,w,bh);
   enabled[0]=r.reachable&&(r.paused?!keys.resume.empty():r.printing&&!keys.pause.empty());
   enabled[1]=r.reachable&&r.active&&!keys.stop.empty();
   enabled[2]=r.reachable&&!keys.light.empty()&&(r.light=="on"||r.light=="off");
   int count=0;for(bool e:enabled)count+=e;
   kh=count?std::max(ui::mm(9),ui::line_height(Font::ICON)+b+2*g):0;
   ky=h-kh-(count?b+g:0);
   int y=lh+g+(progress?bh+g:0);
   for(auto&m:metrics)show(m.bg,false);
   for(auto&o:headings)show(o,false);
   int available=std::max(1,(count?ky-g:h)-y);
   bool job=r.active;
   bool temps=r.reachable;
   int n=0;for(int i=0;i<4;i++)if(r.configured[i])n++;
   int tr=temps?(n+2+1)/2:0;
   int rows=1+(job?1:0)+tr;
   int sections=1+(temps?1:0)+(job?1:0);
   int header= b;
   if(available<rows*(2*b+g)+sections*(b+g))header=0;
   int mh=std::min(ui::px(72),std::max(1,(available-sections*(header+g)-rows*g)/rows)),mw=(w-g)/2,idx=0,hs=0;
   auto heading=[&](const char*name){if(header){auto*o=headings[hs++];show(o,true);line(o,name,Font::BODY,0,y,w,header);ui::set_color(o,theme::MUTED);y+=header+g;}};
   auto pair=[&](const char*k1,const std::string&v1,const char*k2,const std::string&v2,Tone t,bool blocks){
     for(int j=0;j<2;j++){auto&m=metrics[idx++];show(m.bg,true);m.draw(j?k2:k1,j?v2:v1,j*(mw+g),y,mw,mh);ink(m.value,t);if(!blocks)lv_obj_set_style_bg_opa(m.bg,LV_OPA_TRANSP,0);else lv_obj_set_style_bg_opa(m.bg,LV_OPA_COVER,0);}
     y+=mh+g;
   };
   if(job){heading("DRUCKAUFTRAG");pair("Restzeit",r.remaining,"Fertig um",r.eta,Tone::NORMAL,false);}
   if(temps){
     heading("TEMPERATUREN");
     int ids[6],nn=0;for(int i=0;i<4;i++)if(r.configured[i])ids[nn++]=i;ids[nn++]=4;ids[nn++]=5;
     const char* names[]={"Düse 1","Düse 2","Düse 3","Düse 4","Heizbett","Schicht"};
     std::string vals[]={r.nozzle[0],r.nozzle[1],r.nozzle[2],r.nozzle[3],r.bed,r.layer};
     for(int i=0;i<nn;i+=2){int a=ids[i],z=i+1<nn?ids[i+1]:-1;pair(names[a],vals[a],z<0?"":names[z],z<0?"":vals[z],Tone::BUSY,true);if(z<0)show(metrics[idx-1].bg,false);else if(z==5)ink(metrics[idx-1].value,Tone::NORMAL);}
   }
   heading("ENERGIE");pair("Leistung",r.power,"Verbrauch",r.energy,Tone::ACCENT,true);
   int x=0;for(int i=0;i<3;i++){
     show(buttons[i].bg,enabled[i]);show(keyicons[i],enabled[i]);if(!enabled[i])continue;
     bx[i]=x;bw[i]=(w-(count-1)*g)/count;
     auto &k=buttons[i];put(k.bg,x,ky,bw[i],kh);lv_obj_set_style_radius(k.bg,ui::px(8),0);
     ui::set_fill(k.bg,i==1&&armed?Tone::ALERT:Tone::NORMAL,theme::TRACK);
     show(k.caption,true);show(k.value,false);
     std::string title=i==0?(r.paused?"Weiter":"Pause"):i==1?(armed?"Bestätigen":"Stopp"):"Licht";
     line(k.caption,title,Font::BODY,0,kh-b-g,bw[i],b);lv_obj_set_style_text_align(k.caption,LV_TEXT_ALIGN_CENTER,0);
     uint32_t ic=i==0?(r.paused?0xF040A:0xF03E4):i==1?0xF04DB:(r.light=="on"?0xF0335:0xF0E4F);
     line(keyicons[i],ui::icon(ic),Font::ICON,x,ky+g,bw[i],ui::line_height(Font::ICON),i==0?Tone::ACCENT:i==1?Tone::ALERT:Tone::BUSY);
     lv_obj_set_style_text_align(keyicons[i],LV_TEXT_ALIGN_CENTER,0);
     x+=bw[i]+g;
   }
   show(note,count>0);if(count)label(note,armed?"Erneut tippen: Druck abbrechen":message,Font::BODY,0,h-b,w,b);
 }
 Controls keys;Reading r;Metric metrics[10],buttons[3];Bar bar;lv_obj_t *status{},*pct{},*note{},*headings[3]{},*keyicons[3]{};int w=0,h=0,ky=0,kh=0,bx[3]{},bw[3]{};bool enabled[3]{};uint32_t armed=0;std::string message;
};
class Total:public tessera::Tile {
 public:
 void create(const tessera::TileContext&c) override{w=c.width;h=c.height;m.make(c.parent);draw();}
 void on_state(JsonObjectConst d) override{total=0;valid=0;for(const char*k:{"power1","power2","power3","power4"}){float v=watts(d["entities"][k]);if(std::isfinite(v)){total+=v;valid++;}}draw();}
 void on_theme() override{draw();}
 private:
 void draw(){m.draw("Gesamtleistung",valid==4?fmt(total," W"):valid?fmt(total," W")+" (Teilwert)":"Keine Daten",0,0,w,h);}
 Metric m;int w=0,h=0,valid=0;float total=0;
};
void Universal3DPrinter::setup(){
  add_tile("printer",[this](){return new PrinterTile(this);});
  add_tile("total_power",[](){return new Total();});
  add_card("details",[](){return new Details();},true);
}
}
