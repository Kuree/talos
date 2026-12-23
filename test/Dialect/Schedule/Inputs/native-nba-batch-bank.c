#include <assert.h>
#include <stdint.h>
#include <string.h>

uint8_t plan, value[40], unknown[40];
uint64_t dirty, summary, __talos_aot_model_ingress_v1[8];
uint64_t bank_value[4], bank_unknown[4], bank_transient[4];
uint32_t bank_valid;
static uint64_t stages, commits;
static uint32_t pending;
typedef void Commit(void *, uint32_t, uint32_t *);
Commit four_state, two_state;

uint32_t talos_rt_v1_static_nba_batch_guard(void *context, const void *p,
                                            uint32_t region) {
  return 1;
}
void talos_rt_v1_static_nba_batch_knownness(void *context, uint64_t low,
                                            uint64_t width, uint64_t before,
                                            uint64_t after) {
  assert(!"a bank capture that changes X/Z bits belongs to the runtime");
}
void talos_rt_v1_static_nba_batch_finish(void *context, uint64_t s, uint64_t c,
                                         uint32_t p) {
  stages += s;
  commits += c;
  pending |= p;
}

enum { Pending = 1, Rewritten = 2, Compared = 3 };

// The root holds bits [8, 208) of both planes: bytes 1 to 25.
static void stage(uint32_t state) {
  memset(value, 0xa5, sizeof(value));
  memset(unknown, 0, sizeof(unknown));
  unknown[3] = 0x10;
  // The capture holds the current value. The bits above the root are junk.
  memset(bank_value, 0, sizeof(bank_value));
  memset(bank_unknown, 0, sizeof(bank_unknown));
  memcpy(bank_value, value + 1, 25);
  memcpy(bank_unknown, unknown + 1, 25);
  bank_value[3] |= UINT64_MAX << 8;
  bank_unknown[3] |= UINT64_MAX << 8;
  memset(bank_transient, 0, sizeof(bank_transient));
  bank_transient[3] = UINT64_MAX << 8;
  bank_valid = state;
  dirty = 5;
  summary = 1;
  stages = commits = pending = 0;
  memset(__talos_aot_model_ingress_v1, 0, sizeof(__talos_aot_model_ingress_v1));
}

static void check(Commit *commit, uint64_t low, uint64_t high) {
  uint8_t before[40], after[40];
  memcpy(before, value, sizeof(value));
  memcpy(after, value, sizeof(value));
  memcpy(after + 1, bank_value, 25);
  uint32_t changed = 8;
  commit(0, 2, &changed);
  assert(!memcmp(value, after, sizeof(value)));
  assert(!bank_valid && dirty == 1 && summary == 1);
  assert(stages == 4 && commits == 4);
  assert(__talos_aot_model_ingress_v1[0] == low &&
         __talos_aot_model_ingress_v1[1] == high);
  assert(changed == (low ? 9 : 8) && pending == (low != 0));
}

int main(void) {
  Commit *forms[] = {four_state, two_state};
  for (unsigned form = 0; form < 2; ++form) {
    Commit *commit = forms[form];
    for (uint32_t state = Pending; state <= Compared; ++state) {
      stage(state);
      check(commit, 0, 0);
      stage(state);
      bank_value[0] ^= 1u << 5;
      check(commit, 3, 0);
      stage(state);
      bank_value[0] ^= UINT64_C(1) << 63;
      check(commit, 1, 2);
      stage(state);
      bank_value[1] ^= 1;
      check(commit, 1, 2);
      stage(state);
      bank_value[2] ^= UINT64_C(1) << 63;
      check(commit, 1, 0);
      stage(state);
      bank_value[3] ^= 1u << 7;
      check(commit, 9, 0);
    }
    // A round trip wakes its consumers. Only a rewritten bank has one: the
    // words of an earlier barrier are stale in a first capture.
    stage(Rewritten);
    bank_transient[0] = 1u << 5;
    bank_transient[3] |= 1;
    check(commit, 11, 0);
    stage(Pending);
    bank_transient[0] = 1u << 5;
    bank_transient[3] |= 1;
    check(commit, 0, 0);
    // Nothing captured.
    stage(0);
    bank_value[0] ^= 1;
    uint32_t changed = 0;
    commit(0, 2, &changed);
    assert(!changed && !stages && value[1] == 0xa5 && dirty == 1);
  }
  // X/Z changes in a whole word and in the last one.
  for (unsigned word = 0; word < 4; word += 3) {
    stage(Pending);
    bank_value[0] ^= 1;
    bank_unknown[word] ^= 4;
    uint8_t before[40];
    memcpy(before, value, sizeof(value));
    uint32_t changed = 0;
    four_state(0, 2, &changed);
    assert(bank_valid == Pending && dirty == 5 && summary == 1 && !changed);
    assert(!memcmp(value, before, sizeof(value)) && !stages && !pending);
  }
  return 0;
}
