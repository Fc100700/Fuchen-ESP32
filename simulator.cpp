// Desktop harness for the actual firmware parser/scheduler. No USB or input APIs.
#include "FuchenHID/player.h"
static unsigned sent=0, releases=0;
static bool accept=true;
static uint64_t clockUs=0;
static Event last;
static bool emit(const Event &e) {
  if (!accept) return false;
  last=e;
  ++sent;
  return true;
}
static bool clearAll() {
  ++releases;
  return true;
}
static Player player(emit, clearAll);

int main() {
  char line[1800];
  while (fgets(line, sizeof(line), stdin)) {
    line[strcspn(line,"\r\n")]=0;
    if (line[0]=='@') {
      // @<advance_us> <connected> <hid_ready> <tick_count>
      unsigned long long delta;
      unsigned connected, ok, n;
      if (sscanf(line+1,"%llu %u %u %u",&delta,&connected,&ok,&n)!=4) return 2;
      clockUs+=delta;
      accept=ok;
      while (n-- && player.tick(clockUs, connected)) {}
      printf("%u %u %u %u %d %d\n", sent, releases, last.op, last.value, last.x, last.y);
    } else {
      puts(player.command(line,clockUs));
    }
    fflush(stdout);
  }
  return 0;
}
