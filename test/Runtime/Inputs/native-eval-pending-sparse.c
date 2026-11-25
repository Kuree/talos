#include "talos/Runtime/Runtime.h"

extern talos_rt_generated_nba_accumulator_256 acc0, acc1, acc63, acc64, acc127,
    acc128, acc4095, acc4096;
static const talos_rt_generated_nba_accumulator_256 *const captures[] = {
    &acc0, &acc1, &acc63, &acc64, &acc127, &acc128, &acc4095, &acc4096};

uint32_t
talos_rt_v1_static_nba_specialization_guard_write(talos_rt_context *context,
                                                  uint32_t root) {
  return 1;
}

talos_rt_status
talos_rt_v1_scheduler_execute_aot_actor(talos_rt_context *context,
                                        uint32_t slot) {
  uint64_t sum = 0;
  for (unsigned i = 0; i != sizeof(captures) / sizeof(*captures); ++i) {
    const talos_rt_generated_nba_accumulator_256 *p = captures[i];
    if (p->valid != 1 || p->exec_region != TALOS_RT_REGION_NBA ||
        p->write_mask[0] != UINT32_MAX)
      return 1;
    sum += p->value[0] + 128 * p->unknown[0];
  }
  return sum == 292 ? 0 : 1;
}

talos_rt_status talos_rt_v1_scheduler_error(talos_rt_context *context) {
  static unsigned calls;
  if (acc4096.valid != 1 || acc4096.exec_region != TALOS_RT_REGION_NBA ||
      acc4096.write_mask[0] != UINT32_MAX || acc4096.value[0] != 8 ||
      acc4096.unknown[0] != 0)
    return 1;
  ++calls;
  acc4096.value[0] = calls % 2 ? 17 : 10;
  acc4096.unknown[0] = calls % 2 ? 2 : 1;
  return 0;
}

talos_rt_status talos_rt_v1_scheduler_prepare_eval_nba_local_write(
    talos_rt_context *context, uint32_t local, uint32_t *region) {
  *region = TALOS_RT_EVAL_NBA_TERMINATED;
  return local == TALOS_RT_REGION_NBA ? 0 : 1;
}
