#include "../src/thrprio.hpp"
#include <cassert>
#include <cstdio>
int main(){
  std::atomic<int> bgRuns{0};
  std::atomic<bool> stop{false};
  std::thread bg([&]{ bgPrio(); while(!stop){ bgYield(); bgRuns++; std::this_thread::sleep_for(std::chrono::milliseconds(5)); } });
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  int a=bgRuns; assert(a>5);
  { FgScope f; assert(fgBusy()==1); std::this_thread::sleep_for(std::chrono::milliseconds(100)); int b=bgRuns; std::this_thread::sleep_for(std::chrono::milliseconds(200)); assert(bgRuns-b<=1); }
  { FgHold h; std::this_thread::sleep_for(std::chrono::milliseconds(400)); int b=bgRuns; std::this_thread::sleep_for(std::chrono::milliseconds(300)); assert(bgRuns-b<=1); }
  std::this_thread::sleep_for(std::chrono::milliseconds(600)); int c=bgRuns; std::this_thread::sleep_for(std::chrono::milliseconds(200)); assert(bgRuns-c>5);
  stop=true; bg.join(); assert(fgBusy()==0 && fgHold()==0); puts("ok"); }
