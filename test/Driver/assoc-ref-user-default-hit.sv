// RUN: talos -O3 -emit-sim %s | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t && env TALOS_RT_GC_THRESHOLD=1 %t 2>&1 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && env TALOS_RT_GC_THRESHOLD=1 %t.bc 2>&1 | FileCheck %s

// IEEE 1800-2023 7.8.6, 7.8.7, 7.9.11, 13.5.2: passing a member inside an
// associative array entry by reference looks up the entry once on hits and
// allocates and reloads only on a miss, keeping a user default independent.
//
// SIM: simulation.assoc.try_read {{.*}} <{entry_only, quiet}>
// SIM-NOT: simulation.assoc.exists
module top;
  typedef struct { int r[$] = '{10, 20}; int v = 1; } row_t;

  row_t with_def[int], no_def[int], four_key[logic [3:0]], seed;

  function automatic int get(const ref int x);
    return x;
  endfunction

  task automatic bump(ref int x);
    x += 5;
  endtask

  initial begin
    seed.r = '{1, 2, 3};
    with_def = '{default: seed, 0: seed, 1: seed};
    // CHECK-NOT: warning:
    // CHECK: hit 1 2 2
    $display("hit %0d %0d %0d",
             get(with_def[0].r[0]), get(with_def[1].r[1]), with_def.num());
    // Misses allocate independent entries cloned from the user default.
    bump(with_def[5].r[0]);
    bump(with_def[6].r[1]);
    // CHECK-NEXT: miss 6 2 1 7 1 2 4
    $display("miss %0d %0d %0d %0d %0d %0d %0d",
             with_def[5].r[0], with_def[5].r[1],
             with_def[6].r[0], with_def[6].r[1],
             with_def[9].r[0], with_def[9].r[1], with_def.num());
    // Declared struct defaults without a user default allocate once on miss.
    bump(no_def[2].r[1]);
    // CHECK-NEXT: decl 10 25 1 1
    $display("decl %0d %0d %0d %0d",
             no_def[2].r[0], no_def[2].r[1], no_def[2].v, no_def.num());
    // Unknown key does not allocate an entry.
    four_key = '{default: seed};
    $display("unk %0d %0d", get(four_key[4'b0x00].r[0]), four_key.num());
    // CHECK-NEXT: unk 1 0
  end
endmodule
