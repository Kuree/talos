#include "talos/Runtime/Runtime.h"
#include <cstdio>

#define TALOS_TEST_STRINGIFY_(text) #text
#define TALOS_TEST_STRINGIFY(text) TALOS_TEST_STRINGIFY_(text)
#define TALOS_TEST_SYMBOL(name) TALOS_TEST_STRINGIFY(__USER_LABEL_PREFIX__) name
extern "C" const talos_rt_native_owner_revocation
    table asm(TALOS_TEST_SYMBOL("__talos_eval_owner_revocation_v1"));

// Read the emitted table through the runtime's C declaration.
int main() {
  std::printf("size %s owners=%u rows=%llu units=%u reserved=%u\n",
              table.size == sizeof(table) ? "matches" : "differs",
              table.owner_count,
              static_cast<unsigned long long>(table.root_count),
              table.unit_count, table.reserved);
  for (uint64_t row = 0; row != table.root_count; ++row)
    std::printf("row owner=%u root=%u flags=%u reserved=%u\n",
                table.roots[row].owner, table.roots[row].static_state,
                table.roots[row].flags, table.roots[row].reserved);
  for (uint32_t owner = 0; owner != table.owner_count; ++owner)
    for (uint32_t index = table.unit_starts[owner];
         index != table.unit_starts[owner + 1]; ++index)
      std::printf("owner %u unit %u\n", owner, table.units[index]);
  std::printf("revoked=%llu mixed=%llu\n",
              static_cast<unsigned long long>(table.revoked[0]),
              static_cast<unsigned long long>(table.mixed[0]));
}
