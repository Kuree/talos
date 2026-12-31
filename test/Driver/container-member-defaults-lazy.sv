// RUN: talos -O3 -emit-sim %s | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t 2>&1 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t.vpi 2>&1 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t.bc 2>&1 | FileCheck %s

// IEEE 1800-2023 7.4.5 Table 7-1, 7.8.6, 7.9.11:
// 1. Live container and associative reads branch around default construction.
// 2. Reading an associative array with a user default using X/Z keys emits no
//    warning.
// 3. A struct with an initialized 4-state-keyed associative member stays
//    two-state across native, bytecode, and full VPI validation.

// SIM: simulation.container.read {{.*}} -> !simulation.unpacked_struct
// SIM: simulation.managed.is_null
// SIM-NEXT: cf.cond_br
// SIM: simulation.assoc.try_read
// SIM: cf.cond_br

// CHECK-NOT: warning:
// CHECK: 19 2 8 7 17 17 3 1
// CHECK-NOT: warning:

module top;
  typedef struct { int m[logic[2:0]] = '{5:8, default:7}; } map_row_t;
  typedef struct { int q[$] = '{5}; } queue_row_t;
  map_row_t q[$], live_row, miss_row;
  queue_row_t amap[logic[3:0]], def_val, zero_val;
  logic [3:0] kx = 4'b0x00, kz = 4'b0z00;
  initial begin
    live_row.m = '{5:19, default:2};
    q.push_back(live_row);
    def_val.q = '{17};
    zero_val.q = '{3};
    amap = '{default:def_val};
    amap[0] = zero_val;
    #1 live_row = q[0];
    miss_row = q[1];
    $display("%0d %0d %0d %0d %0d %0d %0d %0d",
             live_row.m[5], live_row.m[6], miss_row.m[5], miss_row.m[6],
             amap[kx].q[0], amap[kz].q[0], amap[0].q[0], amap.num());
  end
endmodule
