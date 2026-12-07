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
  char b[48]; snprintf(b,sizeof(b),"%.*f%s",decimals,v,suffix); return b;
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
  bool reachable=false,active=false;
  float pct=NAN;
  void parse(JsonObjectConst d) {
    auto es=d["entities"].as<JsonObjectConst>();
    auto s=state(es["status"]); std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c){return std::tolower(c);});
    auto online=state(es["online"]), supply=state(es["supply"]);
    reachable=supply!="off" && online!="off" && !missing(s) && s!="offline" && s!="off";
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
    remaining=active?duration(es["remaining"]):"-";
    power=fmt(watts(es["power"])," W");
    auto energy_entity=es["energy"].as<JsonObjectConst>();
    auto eu=unit(energy_entity); float en=num(energy_entity);
    energy=eu=="Wh"?fmt(en/1000," kWh",2):eu=="kWh"?fmt(en," kWh",2):"-";
    bed=reachable?fmt(num(es["bed"]),"°C"):"-";
    layer=reachable?state(es["layer"]):"-"; if(missing(layer)) layer="-";
    for(int i=0;i<4;i++){char k[12];snprintf(k,sizeof(k),"nozzle%d",i+1);nozzle[i]=reachable?fmt(num(es[k]),"°C"):"-";}
  }
};
struct Lines {
  lv_obj_t *labels[12]{};
  int count=0,w=0,h=0;
  void make(lv_obj_t *p,int width,int height,int n) {
    w=width;h=height;count=n;
    for(int i=0;i<n;i++){labels[i]=ui::label(p,Font::BODY,theme::INK);lv_obj_set_width(labels[i],w);lv_label_set_long_mode(labels[i],LV_LABEL_LONG_DOT);}
  }
  void draw(const std::string *lines,int n) {
    int y=0;
    for(int i=0;i<count;i++){
      auto *o=labels[i];Font f=i==0?Font::TITLE:Font::BODY;
      if(ui::line_height(f)>h-y) f=Font::BODY;
      int lh=ui::line_height(f);
      if(i>=n||lines[i].empty()||y+lh>h){lv_obj_add_flag(o,LV_OBJ_FLAG_HIDDEN);continue;}
      lv_obj_remove_flag(o,LV_OBJ_FLAG_HIDDEN);
      ui::set_font(o,f);ui::set_color(o,i==0?theme::INK:theme::INK_SOFT);
      ui::set_text(o,lines[i]);lv_obj_set_pos(o,0,y);lv_obj_set_height(o,lh);y+=lh;
    }
  }
};
class PrinterTile:public tessera::Tile {
 public:
  explicit PrinterTile(Universal3DPrinter *p):plugin(p){}
  void create(const tessera::TileContext &c) override {
    name=c.name;entity=c.entity;tile=c.tile;face.make(c.parent,c.width,c.height,4);
    if(name.empty())name="3D Drucker";draw();
  }
  void on_state(JsonObjectConst d) override {r.parse(d);draw();}
  void on_theme() override {draw();}
  void on_tap() override {tessera::open_card(plugin->plugin_id(),"details","",tile,name.c_str());}
 private:
  void draw(){std::string l[]={name,r.status+(r.active?"  "+r.progress:""),r.active?"Rest: "+r.remaining:"","Leistung: "+r.power};face.draw(l,4);}
  Universal3DPrinter *plugin;std::string name,entity;int tile=-1;Reading r;Lines face;
};
class Details:public tessera::Card {
 public:
  void open(const tessera::CardContext &c) override {face.make(c.parent,c.width,c.height,10);draw();}
  void on_state(JsonObjectConst d) override {r.parse(d);draw();}
  void on_theme() override {draw();}
 private:
  void draw(){std::string l[]={r.status+"  "+r.progress,"Restzeit: "+r.remaining,"Leistung: "+r.power,"Energie: "+r.energy,"Heizbett: "+r.bed,"Duese 1: "+r.nozzle[0],r.nozzle[1]=="-"?"":"Duese 2: "+r.nozzle[1],r.nozzle[2]=="-"?"":"Duese 3: "+r.nozzle[2],r.nozzle[3]=="-"?"":"Duese 4: "+r.nozzle[3],"Schicht: "+r.layer};face.draw(l,10);}
  Reading r;Lines face;
};
class Total:public tessera::Tile {
 public:
  void create(const tessera::TileContext &c) override {face.make(c.parent,c.width,c.height,2);draw();}
  void on_state(JsonObjectConst d) override {
    float v[4]={watts(d["entities"]["power1"]),watts(d["entities"]["power2"]),watts(d["entities"]["power3"]),watts(d["entities"]["power4"])};
    total=0;valid=0;for(float x:v)if(std::isfinite(x)){total+=x;valid++;}draw();
  }
  void on_theme() override {draw();}
 private:
  void draw(){std::string l[]={"Gesamtleistung",valid==4?fmt(total," W"):valid?fmt(total," W")+" (Teilwert)":"Keine Daten"};face.draw(l,2);}
  Lines face;float total=0;int valid=0;
};
void Universal3DPrinter::setup(){
  add_tile("printer",[this](){return new PrinterTile(this);});
  add_tile("total_power",[](){return new Total();});
  add_card("details",[](){return new Details();},true);
}
}
