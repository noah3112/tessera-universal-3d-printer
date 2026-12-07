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
 void draw(const std::string&k,const std::string&v,int x,int y,int w,int h){put(bg,x,y,w,h);ui::set_fill(bg,Tone::NORMAL,theme::TRACK);lv_obj_set_style_radius(bg,ui::px(8),0);int p=ui::px(5);Font f=Font::TITLE;if(ui::text_width(v,f)>w-2*p||ui::line_height(f)+ui::line_height(Font::BODY)>h-2*p)f=Font::BODY;int a=ui::line_height(Font::BODY),b=ui::line_height(f);int top=std::max(0,(h-a-b)/2);label(caption,k,Font::BODY,p,top,w-2*p,a);ui::set_color(caption,theme::MUTED);label(value,v,f,p,top+a,w-2*p,b);}
};
struct Controls {std::string pause,resume,stop,light;};
static Controls controls;
class PrinterTile:public tessera::Tile {
 public:
 explicit PrinterTile(Universal3DPrinter*p):plugin(p){}
 void create(const tessera::TileContext&c) override {
   name=c.name; if(name.empty())name="3D Drucker";tile=c.tile;w=c.width;h=c.height;
   keys.pause=c.options["pause"]|"";keys.resume=c.options["resume"]|"";keys.stop=c.options["stop"]|"";keys.light=c.options["light"]|"";
   for(auto &o:ls){o=ui::label(c.parent,Font::BODY,theme::INK);lv_label_set_long_mode(o,LV_LABEL_LONG_DOT);}bar.make(c.parent);draw();
 }
 void on_state(JsonObjectConst d) override{r.parse(d);draw();}
 void on_theme() override{draw();}
 void on_tap() override{controls=keys;tessera::open_card(plugin->plugin_id(),"details","",tile,name.c_str());}
 private:
 void draw(){
   int b=ui::line_height(Font::BODY),t=ui::line_height(Font::TITLE),g=ui::px(3),bh=ui::px(5);
   Font f=ui::text_width(name,Font::TITLE)<=w?Font::TITLE:Font::BODY;
   int nh=ui::line_height(f);label(ls[0],name,f,0,0,w,nh);
   std::string stat=r.status+(r.active?"  "+r.progress:"");
   int sy=nh+g;label(ls[1],stat,Font::BODY,0,sy,w,b);ui::set_tone(ls[1],tone(r),theme::INK);
   int by=sy+b+g;bool room=by+bh+b+g<=h;show(bar.track,room);if(room)bar.draw(r.pct,0,by,w,bh);
   int bottom=h-b;label(ls[2],r.power,Font::BODY,0,bottom,w,b);
   bool rest=r.active&&by+bh+g+b<=bottom;show(ls[3],rest);if(rest)label(ls[3],r.remaining,Font::BODY,0,by+bh+g,w,b);
 }
 Universal3DPrinter*plugin;Controls keys;std::string name;int tile=-1,w=0,h=0;Reading r;lv_obj_t*ls[4]{};Bar bar;
};
class Details:public tessera::Card {
 public:
 explicit Details():keys(controls){}
 void open(const tessera::CardContext&c) override{
   w=c.width;h=c.height;
   status=ui::label(c.parent,Font::TITLE,theme::INK);pct=ui::label(c.parent,Font::TITLE,theme::INK);lv_obj_set_style_text_align(pct,LV_TEXT_ALIGN_RIGHT,0);
   bar.make(c.parent);for(auto&m:metrics)m.make(c.parent);
   for(auto &k:buttons)k.make(c.parent);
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
   if(hit==1){if(!armed){armed=tessera::epoch()+5;draw();return;}armed=0;sent=tessera::action("button.press",keys.stop.c_str());}
   if(hit==2){armed=0;sent=tessera::wish(keys.light.c_str(),tessera::Wish::ON_OFF,r.light=="on"?"off":"on");}
   message=sent?"Gesendet":"Nicht gesendet";draw();
 }
 private:
 void draw(){
   int g=ui::px(5),lh=ui::line_height(Font::TITLE),b=ui::line_height(Font::BODY),bh=ui::px(7);
   label(status,r.status,Font::TITLE,0,0,w*2/3,lh);ui::set_tone(status,tone(r),theme::INK);
   label(pct,r.active?r.progress:"",Font::TITLE,w*2/3,0,w-w*2/3,lh);
   bar.draw(r.pct,0,lh+g,w,bh);
   enabled[0]=r.reachable&&(r.paused?!keys.resume.empty():r.printing&&!keys.pause.empty());
   enabled[1]=r.reachable&&r.active&&!keys.stop.empty();
   enabled[2]=r.reachable&&!keys.light.empty()&&(r.light=="on"||r.light=="off");
   int count=0;for(bool e:enabled)count+=e;
   kh=count?std::max(ui::mm(9),2*b+g):0;ky=h-kh-b-g;
   int y=lh+bh+2*g;
   std::string names[10]={"Restzeit","Fertig um","Leistung","Energie","Heizbett","Schicht","Düse 1","Düse 2","Düse 3","Düse 4"};
   std::string values[10]={r.remaining,r.eta,r.power,r.energy,r.bed,r.layer,r.nozzle[0],r.nozzle[1],r.nozzle[2],r.nozzle[3]};
   int ids[10],n=0;for(int i=0;i<10;i++)if(i<6||r.configured[i-6]||i==6)ids[n++]=i;
   int rows=(n+1)/2;int room=(count?ky-g:h)-y;int mh=std::max(1,(room-(rows-1)*g)/rows);int mw=(w-g)/2;
   for(int i=0;i<10;i++){show(metrics[i].bg,i<n);if(i<n)metrics[i].draw(names[ids[i]],values[ids[i]],(i%2)*(mw+g),y+(i/2)*(mh+g),mw,mh);}
   int x=0;for(int i=0;i<3;i++){show(buttons[i].bg,enabled[i]);if(enabled[i]){bx[i]=x;bw[i]=(w-(count-1)*g)/count;buttons[i].draw(i==0?(r.paused?"Weiter":"Pause"):i==1?(armed?"Bestätigen":"Stopp"):"Licht",i==2?(r.light=="on"?"An":"Aus"):i==1&&armed?"Tippen":"",x,ky,bw[i],kh);x+=bw[i]+g;}}
   show(note,count>0);if(count)label(note,armed?"Erneut tippen: Druck abbrechen":message,Font::BODY,0,h-b,w,b);
 }
 Controls keys;Reading r;Metric metrics[10],buttons[3];Bar bar;lv_obj_t *status{},*pct{},*note{};int w=0,h=0,ky=0,kh=0,bx[3]{},bw[3]{};bool enabled[3]{};uint32_t armed=0;std::string message;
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
