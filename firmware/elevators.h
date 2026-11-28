// Four independent lifts share hall calls in an eight-storey office building.
#pragma once
#include <cstdio>
#include "pixels.h"
#include "esphome/core/preferences.h"

namespace elevators {
constexpr int FLOORS = 8, CARS = 4, PEOPLE = 28, CAPACITY = 5, PITCH = 16;
constexpr uint32_t MAGIC = 0x454c5601;
enum RiderState : uint8_t { FREE, WAITING, RIDING, LEAVING };
struct Rider {
  uint8_t state, origin, destination, car, coat, walk;
  uint16_t wait;
};
struct Lift {
  int16_t height;  // half pixels above the lobby
  uint8_t target, doors;
};
struct Building {
  uint32_t magic, delivered, ticks;
  Lift lifts[CARS];
  Rider people[PEOPLE];
};
inline Building building{};
inline esphome::ESPPreferenceObject pref;
inline int local_hour = -1, inspected = -1, until_arrival = 15;
inline uint32_t last_save = 0;
inline int shaft(int c) { return 17 + 16*c; }
inline int floor_y(int f) { return 139 - PITCH*f; }
inline int height_of(int f) { return 2*PITCH*f; }
inline int hour() { return local_hour >= 0 ? local_hour : (8 + building.ticks/3600) % 24; }
inline void set_hour(int h) { if (h >= 0 && h < 24) local_hour = h; }
enum Traffic { MORNING, LUNCH_OUT, LUNCH_IN, EVENING, NORMAL, NIGHT };
inline Traffic traffic() {
  const int h=hour();
  if (h<7 || h>=20) return NIGHT;
  if (h<=10) return MORNING;
  if (h==12) return LUNCH_OUT;
  if (h==13) return LUNCH_IN;
  if (h>=16) return EVENING;
  return NORMAL;
}
inline int load(int c, int state) {
  int total = 0;
  for (const auto &p : building.people) if (p.state == state && p.car == c) total++;
  return total;
}
inline int choose_car(int origin, int destination) {
  int best = 0, lowest = 100000;
  for (int c = 0; c < CARS; c++) {
    const Lift &l = building.lifts[c];
    const int approach = height_of(origin) - l.height;
    const int travel = height_of(l.target) - l.height;
    int score = abs(approach) + load(c, WAITING)*27 + load(c, RIDING)*9;
    if (travel && (travel*approach < 0 || travel*(destination-origin) < 0)) score += 78;
    if (load(c, RIDING) == CAPACITY) score += 80;
    if (score < lowest) { best = c; lowest = score; }
  }
  return best;
}
inline void arrival() {
  for (auto &p : building.people) {
    if (p.state != FREE) continue;
    int from=px::irange(0,FLOORS-1);
    int to=(from+px::irange(1,FLOORS-1))%FLOORS;
    if (px::frand()<.82f) {
      switch (traffic()) {
        case MORNING: from=0; to=px::irange(1,FLOORS-1); break;
        case EVENING: from=px::irange(1,FLOORS-1); to=0; break;
        // Level two has a canteen, and the lobby serves the street.
        case LUNCH_OUT: from=px::irange(2,FLOORS-1); to=px::irange(0,1); break;
        case LUNCH_IN: from=px::irange(0,1); to=px::irange(2,FLOORS-1); break;
        default: break;
      }
    }
    p = {WAITING, uint8_t(from), uint8_t(to), uint8_t(choose_car(from,to)),
         uint8_t(px::irange(0,4)), 0, 0};
    return;
  }
}
inline void exchange(int c) {
  const int floor = building.lifts[c].target;
  int occupied = load(c, RIDING);
  for (auto &p : building.people) {
    if (p.car == c && p.state == RIDING && p.destination == floor) {
      p.state = LEAVING; p.walk = 0; occupied--;
      building.delivered++;
    }
  }
  for (auto &p : building.people) {
    if (p.car == c && p.state == WAITING && p.origin == floor && occupied < CAPACITY) {
      p.state = RIDING; occupied++;
    }
  }
}
inline bool dispatch(int c) {
  Lift &l = building.lifts[c];
  const int occupied = load(c, RIDING);
  int best = -1, lowest = 100000;
  for (const auto &p : building.people) {
    if (p.car != c) continue;
    const bool aboard = p.state == RIDING;
    if (!aboard && (p.state != WAITING || occupied == CAPACITY)) continue;
    const int floor = aboard ? p.destination : p.origin;
    int score = abs(height_of(floor) - l.height);
    if (!aboard) score += 24;
    score -= std::min<int>(p.wait/3, 250);
    if (score < lowest) { lowest = score; best = floor; }
  }
  if (best < 0) return false;
  l.target = best;
  return true;
}
inline void tick() {
  building.ticks++;
  if (--until_arrival <= 0) {
    arrival();
    const Traffic period=traffic();
    if (period==NIGHT) until_arrival=px::irange(100,170);
    else if (period==NORMAL) until_arrival=px::irange(50,95);
    else until_arrival=px::irange(22,54);
  }
  for (auto &p : building.people) {
    if (p.state == WAITING || p.state == RIDING) {
      if (p.wait < 65535) p.wait++;
    } else if (p.state == LEAVING && ++p.walk >= 45) p.state = FREE;
  }
  for (int c = 0; c < CARS; c++) {
    Lift &l = building.lifts[c];
    if (l.doors) {
      if (l.doors == 14) exchange(c);
      l.doors--;
      continue;
    }
    if (l.height == height_of(l.target) && !dispatch(c)) continue;
    int distance = height_of(l.target) - l.height;
    l.height += std::clamp(distance, -2, 2);
    if (l.height == height_of(l.target)) l.doors = 20;
  }
}
inline bool valid() {
  if (building.magic != MAGIC) return false;
  for (const auto &l : building.lifts)
    if (l.height < 0 || l.height > height_of(FLOORS-1) || l.target >= FLOORS || l.doors > 20) return false;
  for (const auto &p : building.people)
    if (p.state > LEAVING || p.origin >= FLOORS || p.destination >= FLOORS || p.car >= CARS || p.coat >= 5) return false;
  return true;
}
inline void init() {
  pref = esphome::global_preferences->make_preference<Building>(MAGIC);
  if (!pref.load(&building) || !valid()) {
    building = {}; building.magic = MAGIC;
    for (int c=0; c<CARS; c++) { building.lifts[c].target = c*2; building.lifts[c].height = height_of(c*2); }
    for (int n=0; n<6; n++) arrival();
  }
  last_save = esphome::millis();
}
inline void person(int x, int feet, uint8_t coat) {
  static const uint16_t colors[] = {px::hex(0xf1b668),px::hex(0x86c8c5),px::hex(0xde8270),px::hex(0xb9c983),px::hex(0xc3a4d6)};
  px::put(x, feet-5, px::hex(0xe1b28b)); px::rect(x-1,feet-4,3,3,colors[coat]);
  px::put(x-1,feet-1,px::hex(0x92a1a4)); px::put(x+1,feet-1,px::hex(0x92a1a4));
}
inline void draw() {
  const uint16_t lettering = px::hex(0xd5dedf), iron = px::hex(0x44565c);
  px::fill(px::hex(0x17272f));
  static const char *const periods[]={"MORNING","LUNCH","LUNCH","EVENING","OFFICE HOURS","NIGHT"};
  px::text(79,4,periods[traffic()],lettering);
  for (int f = 0; f < FLOORS; f++) {
    const int y = floor_y(f);
    px::rect(78,y-14,80,14,px::hex(f%2 ? 0x35454a : 0x3b4648));
    for (int x=82; x<150; x+=17) {
      px::rect(x,y-12,11,7,px::hex(0x23343a));
      const bool lit = ((f*3+x/18)%5 != 0) && (hour()>=6 && hour()<21);
      px::rect(x+1,y-11,4,5,px::hex(lit ? 0xbeac85 : 0x536b74));
      px::rect(x+6,y-11,4,5,px::hex(lit ? 0xd3bb8c : 0x496572));
    }
    px::hline(10,y,148,iron);
    char num[3]; snprintf(num,sizeof(num),"%d",f+1);
    px::text(3,y-8,f ? num : "L",lettering);
    int queued=0;
    for (const auto &p : building.people) {
      if (p.state == WAITING && p.origin == f) {
        if (queued < 15) person(81+queued*5,y,p.coat);
        queued++;
      }
      if (p.state == LEAVING && p.destination == f) person(80+7*p.walk/4,y,p.coat);
    }
  }
  for (int c=0; c<CARS; c++) {
    const Lift &l = building.lifts[c];
    const int x = shaft(c), y = floor_y(0) - l.height/2;
    px::rect(x-3,14,15,126,px::hex(0x142128));
    px::vline(x-2,14,126,iron); px::vline(x+10,14,126,iron);
    px::vline(x+3,13,y-22,px::hex(0x708286));
    px::rect(x-1,y-11,11,12,px::hex(0xb5c5bf)); px::rect(x,y-10,9,9,px::hex(0x344446));
    const int aperture = l.doors ? std::min(4, std::min<int>(20-l.doors,l.doors)) : 0;
    if (aperture) {
      int n=0;
      for (const auto &p : building.people) if (p.car==c && p.state==RIDING && n++<3) person(x+1+(n-1)*3,y-1,p.coat);
    }
    px::rect(x,y-9,4-aperture,8,px::hex(0x769598));
    px::rect(x+5+aperture,y-9,4-aperture,8,px::hex(0x557982));
    const char name[] = {char('A'+c),0};
    px::text(x+2,4,name,inspected == c ? px::hex(0xeab766) : lettering);
  }
  int waiting=0, longest=0;
  for (const auto &p : building.people) if (p.state==WAITING) { waiting++; longest=std::max<int>(longest,p.wait); }
  char caption[27];
  if (inspected<0) snprintf(caption,sizeof(caption),"QUEUE %d",waiting);
  else {
    const int c=inspected;
    snprintf(caption,sizeof(caption),"CAR %c  RIDERS %d/5",'A'+c,load(c,RIDING));
  }
  px::text(3,150,caption,lettering);
  if (inspected < 0) {
    snprintf(caption,sizeof(caption),"WAIT %dS",longest/10);
    px::text(157-px::text_width(caption),150,caption,px::hex(0xa5b5b8));
  }
}
inline void frame() {
  if (px::poll() == px::TAP) {
    int c = (px::event_x-14)/16;
    if (px::event_x<14 || px::event_x>76 || c==inspected) inspected=-1;
    else inspected=std::clamp(c,0,CARS-1);
  }
  tick(); draw(); px::present();
  const uint32_t now=esphome::millis();
  if (now-last_save >= 300000 && pref.save(&building)) last_save=now;
}
}  // namespace elevators
