#pragma once
// Shared by the detached Fill worker and the cancellable Move gesture.
// Pixels with alpha zero are holes. Only intact source patches are donors.
#include "../api/fillprotocol.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <limits>
#include <queue>
#include <random>
#include <vector>

#include <functional>

namespace oma::synthesis {
struct Point { int x,y; };
struct Front { int known,at,version; bool operator<(const Front &o)const {return known!=o.known ? known<o.known : at>o.at;} };

inline int fill(int w,int h,const std::vector<float> &source,std::vector<float> &out,
                const std::function<bool(double)> &cancel = {}) {
 if(w<8 || h<8 || w>2048 || h>2048 || uint64_t(w)*h>OMA_FILL_MAX_PIXELS ||
    source.size()!=size_t(w)*h*4)return 2;
 const int n=w*h,r=3;
 std::vector<uint8_t> known(n);int missing=0;
 for(int i=0;i<n;++i) {
  for(int c=0;c<4;++c)if(!std::isfinite(source[i*4+c]))return 2;
  if(source[i*4+3]!=0 && source[i*4+3]!=1)return 2;
  known[i]=source[i*4+3]==1;missing+=!known[i];
 }
 if(!missing || missing>int(OMA_FILL_MAX_HOLES))return 2;
 out=source;
 std::vector<int> integral((w+1)*(h+1));
 for(int y=0;y<h;++y)for(int x=0;x<w;++x)
  integral[(y+1)*(w+1)+x+1]=!known[y*w+x]+integral[y*(w+1)+x+1]+integral[(y+1)*(w+1)+x]-integral[y*(w+1)+x];
 std::vector<Point> donors;
 for(int y=r;y<h-r;++y)for(int x=r;x<w-r;++x) {
  int x0=x-r,y0=y-r,x1=x+r+1,y1=y+r+1;
  if(integral[y1*(w+1)+x1]-integral[y0*(w+1)+x1]-integral[y1*(w+1)+x0]+integral[y0*(w+1)+x0]==0)donors.push_back({x,y});
 }
 if(donors.empty())return 3;
 std::priority_queue<Front> frontier;std::vector<int> version(n);
 auto enqueue=[&](int x,int y) {
  int at=y*w+x;
  if(known[at])return;
  int count=0;
  for(int yy=std::max(0,y-r);yy<std::min(h,y+r+1);++yy)
   for(int xx=std::max(0,x-r);xx<std::min(w,x+r+1);++xx)count+=known[yy*w+xx];
  ++version[at];if(count)frontier.push({count,at,version[at]});
 };
 for(int y=0;y<h;++y)for(int x=0;x<w;++x)enqueue(x,y);
 std::mt19937 rng(0x6f6d61);
 std::vector<Point> samples;
 const int initial=missing;
 while(missing) {
  if(cancel && cancel(1.-double(missing)/initial))return 7;
  while(!frontier.empty() && (known[frontier.top().at] || version[frontier.top().at]!=frontier.top().version))frontier.pop();
  if(frontier.empty())return 4;
  int at=frontier.top().at,x=at%w,y=at/w;frontier.pop();
  samples.clear();
  for(int dy=-r;dy<=r;++dy)for(int dx=-r;dx<=r;++dx)
   if(x+dx>=0 && x+dx<w && y+dy>=0 && y+dy<h && known[(y+dy)*w+x+dx])samples.push_back({dx,dy});
  // A single near match can extend an unrelated edge into the hole.
  // Keep six distinct donors, ordered by error on the known neighbours.
  constexpr int capacity = 6;
  struct Candidate { int offset; double cost; };
  Candidate matches[capacity];
  int count = 0;
  const size_t attempts = std::min<size_t>(8192, donors.size());
  for (size_t trial = 0; trial < attempts; ++trial) {
   const Point p = donors[donors.size() <= attempts ? trial : rng() % donors.size()];
   const int offset = p.y*w + p.x;
   const double limit = count < capacity ? std::numeric_limits<double>::infinity() : matches[count-1].cost;
   double cost = 0;
   for (const auto &s : samples) {
    const int delta = s.y*w + s.x, from = (offset+delta)*4, to = (at+delta)*4;
    for (int c = 0; c < 3; ++c) {
     const double difference = double(source[from+c]) - out[to+c];
     cost += difference * difference;
    }
    if (cost >= limit) break;
   }
   if (cost >= limit) continue;
   if (cost == 0) {
    // Repeating patterns and constant signed/HDR colours stay exact.
    matches[0] = {offset, 0};
    count = 1;
    break;
   }
   int rank = 0;
   while (rank < count && matches[rank].cost < cost) ++rank;
   bool duplicate = false;
   for (int i = rank; i < count && matches[i].cost == cost; ++i)
    if (matches[i].offset == offset) duplicate = true;
   if (duplicate) continue;
   count = std::min(count+1, capacity);
   for (int k = count-1; k > rank; --k) matches[k] = matches[k-1];
   matches[rank] = {offset, cost};
  }
  // Move at most 20% towards the inverse-error weighted mean. The best
  // donor supplies most of the texture, even when several scores are close.
  double weights[capacity]{}, sum = 1;
  for (int i = 1; i < count; ++i) {
   const double ratio = matches[0].cost / matches[i].cost;
   weights[i] = ratio * ratio;
   sum += weights[i];
  }
  const double strength = .20 / sum;
  for (int dy = -r; dy <= r; ++dy) for (int dx = -r; dx <= r; ++dx) {
   if (x+dx < 0 || x+dx >= w || y+dy < 0 || y+dy >= h) continue;
   const int delta = dy*w + dx, to = at + delta;
   if (known[to]) continue;
   for (int c = 0; c < 3; ++c) {
    const double best = source[(matches[0].offset+delta)*4+c];
    double correction = 0;
    for (int i = 1; i < count; ++i)
     correction += weights[i] * (source[(matches[i].offset+delta)*4+c] - best);
    out[to*4+c] = float(best + strength*correction);
   }
   out[to*4+3] = 1;
   known[to] = 1;
   --missing;
  }
  for(int yy=std::max(0,y-2*r);yy<std::min(h,y+2*r+1);++yy)
   for(int xx=std::max(0,x-2*r);xx<std::min(w,x+2*r+1);++xx)enqueue(xx,yy);
 }
 return 0;
}
}  // namespace oma::synthesis
