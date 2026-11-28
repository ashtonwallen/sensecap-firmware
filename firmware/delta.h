// Distributaries compete for discharge on a gently sloping, erodible coastal plain.
#pragma once
#include <cstdio>
#include "pixels.h"
#include "esphome/core/preferences.h"

namespace delta {
constexpr int COLS=64, ROWS=57, COUNT=COLS*ROWS, MAP_H=145;
constexpr float SEA=64.0f;
constexpr uint32_t MAGIC=0x444c5402;
constexpr int BANK_BYTES=(COUNT+7)/8;
struct Snapshot {
  uint32_t magic, ticks;
  int32_t day;
  uint16_t elevation[COUNT];  // 1/256 bed-height units
  uint8_t previous_day, banks[BANK_BYTES], dated_banks[BANK_BYTES];
};
struct Cell {
  float bed, water, sediment, split[3];
};
struct Fleck { int x, y; uint8_t phase; bool silt; };
inline Snapshot *snap=nullptr;
inline Cell *land=nullptr;
inline Fleck flecks[63]{};
inline esphome::ESPPreferenceObject pref;
inline bool overlay=false, clock_seen=false;
inline uint32_t last_save=0;
inline float discharge=0;
inline int idx(int x,int y) { return y*COLS+x; }
inline uint32_t hash(int x,int y) {
  uint32_t n=uint32_t(x)*0x9e3779b1u+uint32_t(y)*0x85ebca77u;
  n=(n^(n>>16))*0x7feb352du; return n^(n>>15);
}
inline float seed_bed(int x,int y) {
  const float center=31+3.5f*sinf(y*.17f);
  const float shore=25+14*expf(-powf((x-34)/19.f,2.f))+1.8f*sinf(x*.32f);
  float height=SEA+(shore-y)*1.45f+1.5f*sinf(x*.46f+y*.24f)+1.4f*cosf(x*.15f-y*.53f);
  const float fan=std::max(0.f,float(y-16));
  const float trunk=fabsf(x-center);
  const float left=fabsf(x-(center-.71f*fan));
  const float right=fabsf(x-(center+.58f*fan));
  const float channel=std::min(trunk,std::min(left,right));
  const float cut=std::clamp(1.f-channel/3.9f,0.f,1.f)*std::clamp((45.f-y)/9.f,0.f,1.f);
  return height-17.f*cut;
}
inline bool dry(int i) {
  return land[i].bed >= SEA && land[i].water < .7f;
}
inline void snapshot_banks(uint8_t *mask) {
  memset(mask,0,BANK_BYTES);
  for (int i=0;i<COUNT;i++) if (dry(i)) mask[i/8] |= uint8_t(1u<<(i%8));
}
inline void set_day(int day) {
  if (!land || !snap || day<=0) return;
  if (day!=snap->day) {
    if (snap->day && day==snap->day+1) {
      // Before SNTP on reboot the simulation can already have run for a while.
      // The dated mask is the last bank observation actually made yesterday.
      if (clock_seen) snapshot_banks(snap->banks);
      else memcpy(snap->banks,snap->dated_banks,BANK_BYTES);
      snap->previous_day=1;
    } else if (snap->day) {
      snapshot_banks(snap->banks); snap->previous_day=0;
    }
    snap->day=day;
    last_save=esphome::millis()-300000u;
  }
  clock_seen=true;
}
// Water and its load travel to the next row. Lower exits capture more of
// the flow. High water spreads across saddles that are dry at base flow.
inline void route(bool evolve) {
  const float season=float(snap->ticks%2400)/2400.f;
  const float rain=std::max(0.f,1.f-fabsf(season-.5f)*6.f);
  discharge=15.f+33.f*rain*rain;
  for (int i=0;i<COUNT;i++) { land[i].water=0; land[i].sediment=0; }
  for (int x=29;x<=33;x++) {
    auto &c=land[x];
    c.water=discharge*(3-abs(x-31))/9.f;
    c.sediment=c.water*(.009f+.031f*rain);
  }
  for (int y=0;y<ROWS-1;y++) for (int x=0;x<COLS;x++) {
    auto &c=land[idx(x,y)];
    if (c.water<.0008f) continue;
    float lowest=1000, level[3];
    for (int d=0;d<3;d++) {
      const int nx=x+d-1;
      level[d]= nx<0 || nx>=COLS ? 1000 : land[idx(nx,y+1)].bed+(d==1 ? 0.f : .26f);
      lowest=std::min(lowest,level[d]);
    }
    const float width=2.4f+.07f*c.water+2.f*rain;
    float total=0;
    for (int d=0;d<3;d++) {
      float fraction=std::max(0.f,1.f-(level[d]-lowest)/width);
      c.split[d]=fraction*fraction;
      total+=c.split[d];
    }
    const float underwater=std::clamp((SEA-c.bed)/5.f,0.f,1.f);
    if (evolve && y>=5) {
      const float drop=std::clamp(c.bed-lowest,0.f,4.f);
      const float capacity=c.water*(.001f+.0045f*drop+.00040f*c.water)*(1.f-.93f*underwater);
      // Deceleration deposits the load. Fast water can scour the bed and carry it farther.
      float change=std::clamp(.33f*(c.sediment-capacity),-.032f,.073f);
      change=std::clamp(change,17.f-c.bed,123.f-c.bed);
      c.bed+=change; c.sediment-=change;
    }
    for (int d=0;d<3;d++) {
      c.split[d]/=total;
      if (!c.split[d]) continue;
      auto &dest=land[idx(x+d-1,y+1)];
      dest.water+=c.water*(1.f-.22f*underwater)*c.split[d];
      dest.sediment+=c.sediment*c.split[d];
    }
  }
}
inline void init() {
  snap=(Snapshot*)heap_caps_calloc(1,sizeof(Snapshot),MALLOC_CAP_SPIRAM);
  land=(Cell*)heap_caps_calloc(COUNT,sizeof(Cell),MALLOC_CAP_SPIRAM);
  if (!land || !snap) return;
  pref=esphome::global_preferences->make_preference<Snapshot>(MAGIC);
  const bool restored=pref.load(snap) && snap->magic==MAGIC;
  if (!restored) { memset(snap,0,sizeof(*snap)); snap->magic=MAGIC; }
  for (int y=0;y<ROWS;y++) for (int x=0;x<COLS;x++) {
    int i=idx(x,y); land[i].bed=restored ? snap->elevation[i]/256.f : seed_bed(x,y);
  }
  route(false);
  if (!restored) snapshot_banks(snap->banks);
  clock_seen=false;
  for (auto &p:flecks) { p.y=ROWS; p.phase=px::irange(0,15); }
  last_save=esphome::millis();
}
inline void advect() {
  for (auto &p:flecks) {
    if (++p.phase%3) continue;
    if (p.y>=ROWS-1 || land[idx(p.x,p.y)].water<.08f) {
      p.x=31+px::irange(-1,1); p.y=0; p.silt=px::irange(0,2)==0;
    } else {
      auto &c=land[idx(p.x,p.y)]; const float n=px::frand();
      p.x=std::clamp(p.x+(n<c.split[0] ? -1 : n<c.split[0]+c.split[1] ? 0 : 1),0,COLS-1);
      p.y++;
    }
  }
}
inline uint16_t terrain(int x,int y) {
  const int i=idx(x,y); const auto &c=land[i];
  const float z=c.bed-SEA;
  const float noise=float(hash(x/2,y/2)%11)/50.f;
  const float shade=std::clamp((z+2.f)/28.f+noise,0.f,1.f);
  uint16_t base;
  if (z<0) base=px::mix(px::hex(0x5a9990),px::hex(0x173d52),std::clamp(-z/26.f,0.f,1.f));
  else if (z<3.5f) base=px::mix(px::hex(0xccbc86),px::hex(0x93a575),std::clamp(z/5.f+noise,0.f,1.f));
  else base=px::mix(px::hex(0x88a281),px::hex(0x406557),shade);
  if (c.water>.012f) {
    const float current=std::clamp(c.water/4.5f,0.f,1.f);
    const uint16_t stream=px::mix(px::hex(0x79a99b),px::hex(0x26667a),current);
    base=px::mix(base,stream,std::clamp(c.water*1.1f,0.f,.96f));
  }
  return base;
}
inline bool old_land(int x,int y) {
  const int i=idx(x,y); return snap->banks[i/8] & (1u<<(i%8));
}
inline void draw() {
  for (int y=0;y<ROWS;y++) for (int x=0;x<COLS;x++) {
    const int left=x*160/COLS, top=y*MAP_H/ROWS;
    px::rect(left,top,(x+1)*160/COLS-left,(y+1)*MAP_H/ROWS-top,terrain(x,y));
    if (overlay && x && y && (old_land(x-1,y)!=old_land(x,y) || old_land(x,y-1)!=old_land(x,y)))
      px::put(left,top,px::hex(0xffdd9c));
  }
  for (const auto &p:flecks) if (p.y<ROWS)
    px::put((p.x*160+80)/COLS,(p.y*MAP_H+72)/ROWS,px::hex(p.silt ? 0xe3c994 : 0x94c7ba));
  px::rect(0,MAP_H,160,160-MAP_H,px::hex(0x193737));
  const char *flow=discharge>30 ? "FLOOD" : discharge>16 ? "FRESHET" : "BASE FLOW";
  px::text(3,150,flow,px::hex(0xdbe5d4));
  const char *banks=overlay ? (snap->previous_day ? "YESTERDAY" : "FIRST BANKS") : "BANKS";
  px::text(157-px::text_width(banks),150,banks,px::hex(overlay ? 0xffdd9c : 0xa9c2b7));
}
inline void frame() {
  if (!land || !snap) return;
  if (px::poll()==px::TAP) overlay=!overlay;
  snap->ticks++; route((snap->ticks%4)==0); advect(); draw(); px::present();
  uint32_t now=esphome::millis();
  if (now-last_save>=300000) {
    for (int i=0;i<COUNT;i++) snap->elevation[i]=uint16_t(std::clamp(land[i].bed*256.f+.5f,0.f,65535.f));
    if (clock_seen) snapshot_banks(snap->dated_banks);
    pref.save(snap); last_save=now;
  }
}
}  // namespace delta
