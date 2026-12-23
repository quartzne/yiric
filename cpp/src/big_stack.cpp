#ifdef __linux__
#include <sys/resource.h>

namespace {

struct BigStack {
  BigStack() {
    const rlim_t want = 64u * 1024u * 1024u;
    rlimit rl{};
    if (getrlimit(RLIMIT_STACK, &rl) != 0 || rl.rlim_cur == RLIM_INFINITY || rl.rlim_cur >= want) return;
    rl.rlim_cur = rl.rlim_max != RLIM_INFINITY && rl.rlim_max < want ? rl.rlim_max : want;
    setrlimit(RLIMIT_STACK, &rl);
  }
};

const BigStack big_stack;

}
#endif
