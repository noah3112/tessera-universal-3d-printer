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
  bool configured[4]{}; std::string eta="-",light,nozzle_target="-",bed_target="-",speed="-";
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
    nozzle_target=reachable?fmt(num(es["nozzle_target"]),"°C"):"-";
    bed_target=reachable?fmt(num(es["bed_target"]),"°C"):"-";
    speed="-";
    if(reachable){
      auto e=es["speed"].as<JsonObjectConst>();
      auto raw=state(e); auto u=unit(e); float v=num(e);
      if(std::isfinite(v)) speed=u.empty()?fmt(v,""):fmt(v,(" "+u).c_str());
      else if(!missing(raw)) speed=raw;
    }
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
struct Controls {std::string pause,resume,stop,light; bool multi=false;};
static Controls controls;
class PrinterTile:public tessera::Tile {
 public:
 explicit PrinterTile(Universal3DPrinter*p):plugin(p){}
 void create(const tessera::TileContext&c) override {
   name=c.name; if(name.empty())name="3D Drucker";tile=c.tile;w=c.width;h=c.height;
   keys.pause=c.options["pause"]|"";keys.resume=c.options["resume"]|"";keys.stop=c.options["stop"]|"";keys.light=c.options["light"]|"";
   for(const char*k:{"nozzle2","nozzle3","nozzle4"}){std::string id=c.options[k]|"";if(!id.empty())keys.multi=true;}
   for(auto &o:ls){o=ui::label(c.parent,Font::BODY,theme::INK);lv_label_set_long_mode(o,LV_LABEL_LONG_DOT);}bar.make(c.parent);symbol=ui::label(c.parent,Font::ICON,theme::INK);dot=ui::block(c.parent,theme::MUTED);draw();
 }
 void on_state(JsonObjectConst d) override{r.parse(d);draw();}
 void on_theme() override{draw();}
 void on_tap() override{controls=keys;tessera::open_card(plugin->plugin_id(),"details","",tile,name.c_str());}
 private:
 void draw(){
   using tessera::CardColor;
   CardColor color=CardColor::GRAY;
   if(r.printing||r.status=="Fertig")color=CardColor::GREEN;
   else if(r.paused||r.status=="Vorbereitung")color=CardColor::ORANGE;
   else if(r.status=="Fehler")color=CardColor::RED;
   else if(r.status=="Bereit")color=CardColor::BLUE;
   else if(r.status=="Offline")color=CardColor::YELLOW;
   ui::set_card_color(color);
   int p=ui::px(5),g=ui::px(4),b=ui::line_height(Font::BODY),bh=ui::px(5);
   int ih=ui::line_height(Font::ICON);
   std::string glyph=ui::icon(PRINTER_ICON);
   int iw=std::max(ih,ui::text_width(glyph,Font::ICON))+g;
   int nw=std::max(1,w-2*p-iw-g);
   bool icon_fits=ui::text_width(name,Font::BODY)<=nw;
   if(!icon_fits){iw=0;nw=w-2*p;}
   show(symbol,icon_fits);
   if(icon_fits){line(symbol,glyph,Font::ICON,p,p,iw,ih);ui::set_tone(symbol,Tone::ACCENT,theme::INK);}
   Font f=ui::text_width(name,Font::TITLE)<=nw?Font::TITLE:Font::BODY;
   int nh=std::max(ui::line_height(f),icon_fits?ih:0);
   line(ls[0],name,f,p+iw+(icon_fits?g:0),p+(nh-ui::line_height(f))/2,nw,ui::line_height(f));
   ui::set_color(ls[0],theme::INK);
   int sy=p+nh+g,ds=ui::px(7);
   put(dot,p,sy+(b-ds)/2,ds,ds);lv_obj_set_style_radius(dot,ds/2,0);ui::set_fill(dot,tone(r),theme::INK_SOFT);
   line(ls[1],r.status,Font::BODY,p+ds+g,sy,w-2*p-ds-g,b);ui::set_tone(ls[1],tone(r),theme::INK);
   bool progress=r.active&&std::isfinite(r.pct);
   std::string main=progress?r.progress:r.power;
   int top=sy+b+g, bottom=h-p-b;
   Font mf=Font::VALUE;
   for(Font candidate:{Font::VALUE,Font::HEADLINE,Font::TITLE,Font::BODY}){
     mf=candidate;
     if(ui::text_width(main,mf)<=w-2*p&&ui::line_height(mf)<=bottom-top-g-(progress?bh+g:0))break;
   }
   int mh=ui::line_height(mf);
   line(ls[2],main,mf,p,top,w-2*p,mh);ui::set_tone(ls[2],progress?Tone::GOOD:Tone::BUSY,theme::INK);
   int by=top+mh+g;
   bool room=progress&&by+bh+g<=bottom;
   show(bar.track,room);
   if(room){bar.draw(r.pct,p,by,w-2*p,bh);ui::set_fill(bar.fill,tone(r),theme::ACCENT);}
   std::string footer=progress?r.remaining+" · "+r.power:r.energy;
   bool foot=bottom>=top+mh+(room?bh+g:0);
   show(ls[3],foot);
   if(foot){line(ls[3],footer,Font::BODY,p,bottom,w-2*p,b);ui::set_tone(ls[3],Tone::ACCENT,theme::INK_SOFT);}
 }
 Universal3DPrinter*plugin;Controls keys;std::string name;int tile=-1,w=0,h=0;Reading r;lv_obj_t*ls[4]{},*symbol{},*dot{};Bar bar;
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
   for(int i=0;i<4;i++)if(p.x>=bx[i]&&p.x<bx[i]+bw[i]&&p.y>=ky&&p.y<ky+kh)hit=i;
   if(hit<0)return;
   if(!enabled[hit]){message=hit==2?(keys.light.empty()?"Licht: Entität fehlt":"Licht nicht verfügbar"):"Aktion derzeit nicht verfügbar";draw();return;}
   bool sent=false;
   if(hit==0||hit==3){armed=0;sent=tessera::action("button.press",hit==3?keys.resume.c_str():keys.pause.c_str());}
   if(hit==1){if(!armed || !tessera::epoch() || tessera::epoch()>=armed){if(!tessera::epoch())return;armed=tessera::epoch()+5;draw();return;}armed=0;sent=tessera::action("button.press",keys.stop.c_str());}
   if(hit==2){armed=0;const bool off=r.light=="on";
     if(keys.light.compare(0,6,"light.")==0)sent=tessera::action(off?"light.turn_off":"light.turn_on",keys.light.c_str());
     else if(keys.light.compare(0,7,"switch.")==0)sent=tessera::action(off?"switch.turn_off":"switch.turn_on",keys.light.c_str());}
   message=sent?"Gesendet":"Nicht gesendet";draw();
 }
 private:
 void draw(){
   int g=ui::px(4),b=ui::line_height(Font::BODY),lh=ui::line_height(Font::TITLE),bh=ui::px(5);
   line(status,r.status,Font::TITLE,0,0,w*2/3,lh,tone(r));
   line(pct,r.progress,Font::TITLE,w*2/3,0,w-w*2/3,lh,Tone::GOOD);
   show(bar.track,true);bar.draw(r.pct,0,lh+g,w,bh);
   enabled[0]=r.reachable&&r.printing&&!keys.pause.empty();
   enabled[1]=r.reachable&&r.active&&!keys.stop.empty();
   enabled[2]=r.reachable&&(keys.light.compare(0,6,"light.")==0||keys.light.compare(0,7,"switch.")==0)&&(r.light=="on"||r.light=="off");
   enabled[3]=r.reachable&&r.paused&&!keys.resume.empty();
   kh=std::max(ui::mm(9),ui::line_height(Font::ICON)+b+2*std::max(2,ui::px(4))+std::max(1,ui::px(2)));ky=h-kh-b-g;
   int y=lh+bh+2*g;
   const bool multi=keys.multi||r.configured[1]||r.configured[2]||r.configured[3];
   int mh=std::max(1,(ky-y-(multi?5:6)*g)/(multi?4:5));
   for(auto&m:metrics)show(m.bg,false);
   for(auto&o:headings)show(o,false);
   auto cell=[&](int i,const std::string&k,const std::string&v,int x,int yy,int ww,Tone t,tessera::CardColor c){
     auto&m=metrics[i];show(m.bg,true);m.draw(k,v,x,yy,ww,mh);
     lv_obj_set_style_bg_color(m.bg,ui::card_color(c),0);
     ink(m.value,t);
   };
   int half=(w-g)/2;
   cell(0,"Restzeit",r.remaining,0,y,half,Tone::NORMAL,tessera::CardColor::GRAY);
   cell(1,"Fertig um",r.eta,half+g,y,w-half-g,Tone::NORMAL,tessera::CardColor::GRAY);
   y+=mh+g;
   if(multi){
   int ids[4],n=0;for(int i=0;i<4;i++)if(i==0||r.configured[i])ids[n++]=i;
   int cw=(w-(n-1)*g)/n;
   for(int j=0;j<n;j++){int i=ids[j];std::string v=r.nozzle[i];if(v.size()>=3&&v.substr(v.size()-1)=="C")v.pop_back();cell(2+j,"T"+std::to_string(i+1),v,j*(cw+g),y,cw,Tone::BUSY,tessera::CardColor::ORANGE);}
   y+=mh+g;
   cell(6,"Heizbett",r.bed,0,y,half,Tone::BUSY,tessera::CardColor::ORANGE);
   cell(7,"Schicht",r.layer,half+g,y,w-half-g,Tone::NORMAL,tessera::CardColor::PURPLE);
   y+=mh+g;

   }else{
     cell(2,"Düse IST",r.nozzle[0],0,y,half,Tone::BUSY,tessera::CardColor::ORANGE);
     cell(3,"Düse SOLL",r.nozzle_target,half+g,y,w-half-g,Tone::BUSY,tessera::CardColor::ORANGE);
     y+=mh+g;
     cell(4,"Heizbett IST",r.bed,0,y,half,Tone::BUSY,tessera::CardColor::ORANGE);
     cell(5,"Heizbett SOLL",r.bed_target,half+g,y,w-half-g,Tone::BUSY,tessera::CardColor::ORANGE);
     y+=mh+g;
     cell(6,"Schicht",r.layer,0,y,half,Tone::NORMAL,tessera::CardColor::PURPLE);
     cell(7,"Tempo",r.speed,half+g,y,w-half-g,Tone::NORMAL,tessera::CardColor::PURPLE);
     y+=mh+g;
   }
   cell(8,"Leistung",r.power,0,y,half,Tone::BUSY,tessera::CardColor::BLUE);
   cell(9,"Verbrauch",r.energy,half+g,y,w-half-g,Tone::ACCENT,tessera::CardColor::BLUE);
   const char* titles[]={"Pause","Stopp","Licht","Weiter"};
   uint32_t icons[]={0xF03E4,0xF04DB,0xF0335,0xF040A};
   int order[]={0,3,1,2};
   for(int j=0;j<4;j++){
     int i=order[j];auto&k=buttons[i];show(k.bg,true);show(keyicons[i],true);
     bw[i]=(w-3*g)/4;bx[i]=j*(bw[i]+g);
     put(k.bg,bx[i],ky,bw[i],kh);lv_obj_set_style_radius(k.bg,ui::px(8),0);
     const Tone accent=i==0?Tone::ACCENT:i==1?Tone::ALERT:i==2?Tone::BUSY:Tone::GOOD;
     const auto hue=i==0?tessera::CardColor::BLUE:i==1?tessera::CardColor::RED:i==2?tessera::CardColor::YELLOW:tessera::CardColor::GREEN;
     const bool light_known=r.reachable&&(r.light=="on"||r.light=="off");
     const bool lit=light_known&&r.light=="on";
     const bool highlight=i==2?lit:enabled[i];
     lv_obj_set_style_border_width(k.bg,highlight?2:1,0);
     lv_obj_set_style_border_color(k.bg,highlight?ui::tone_color(accent,theme::INK):ui::color(theme::TRACK),0);
     lv_obj_set_style_bg_color(k.bg,highlight?lv_color_mix(ui::card_color(hue),ui::color(theme::TRACK),i==2?180:105):ui::color(theme::TRACK),0);
     show(k.caption,true);show(k.value,false);
     const int ih=ui::line_height(Font::ICON), pad=std::max(2,ui::px(4));
     const int sep=std::max(1,ui::px(2));
     const bool fits=ih+b+sep+2*pad<=kh;
     const int stack=fits?ih+sep+b:b;
     const int top=std::max(pad,(kh-stack)/2);
     std::string text=i==1&&armed?"OK?":i==2?(light_known?(lit?"Licht AN":"Licht AUS"):"Licht ?"):titles[i];
     line(k.caption,text,Font::BODY,pad,top+(fits?ih+sep:0),bw[i]-2*pad,b);
     lv_obj_set_style_text_align(k.caption,LV_TEXT_ALIGN_CENTER,0);
     if(highlight)ui::set_tone(k.caption,accent,theme::INK);
     else ui::set_color(k.caption,enabled[i]?theme::INK:theme::MUTED);
     show(keyicons[i],fits);
     if(fits){
       line(keyicons[i],ui::icon(icons[i]),Font::ICON,bx[i],ky+top,bw[i],ih,highlight?accent:Tone::NORMAL);
       lv_obj_set_style_text_align(keyicons[i],LV_TEXT_ALIGN_CENTER,0);
       if(!highlight)ui::set_color(keyicons[i],theme::MUTED);
     }
   }
   show(note,true);label(note,armed?"Erneut tippen: Druck abbrechen":message,Font::BODY,0,h-b,w,b);
 }
 Controls keys;Reading r;Metric metrics[10],buttons[4];Bar bar;lv_obj_t *status{},*pct{},*note{},*headings[3]{},*keyicons[4]{};int w=0,h=0,ky=0,kh=0,bx[4]{},bw[4]{};bool enabled[4]{};uint32_t armed=0;std::string message;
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
