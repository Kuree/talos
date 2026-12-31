// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR
// RUN: talos -O3 -emit-llvm %s -o - | FileCheck %s --check-prefix=NATIVE

// IEEE 1800-2023 21.2.3: a monitor displays a large structure when a member
// differs, also in X and Z, and not when a member changes and changes back
// within the time step.
module top;
  typedef struct {
    bit flags[600];
    int count;
    logic last;
  } record_t;
  record_t r;
  initial begin
    $monitor("%0d %p", $time, r);
    #1 r.flags[0] = 1;
    #0 r.flags[0] = 0;
    #1 r.flags[599] = 1;
    #1 r.last = 0;
    #1 r.last = 'z;
    #1 r.count = 7;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}0 '{flags:'{0, 0, {{.*}}, 0, 0}, count:0, last:x}
// CHECK-NEXT: {{^}}2 '{flags:'{0, 0, {{.*}}, 0, 1}, count:0, last:x}
// CHECK-NEXT: {{^}}3 '{flags:'{0, 0, {{.*}}, 0, 1}, count:0, last:0}
// CHECK-NEXT: {{^}}4 '{flags:'{0, 0, {{.*}}, 0, 1}, count:0, last:z}
// CHECK-NEXT: {{^}}5 '{flags:'{0, 0, {{.*}}, 0, 1}, count:7, last:z}
// CHECK-NOT: flags

// One load supplies the bits that are compared, without taking the structure
// apart.
// IR: simulation.monitor.current
// IR: %[[VALUE:.*]] = simulation.ref.load
// IR-NEXT: simulation.aggregate.bits %[[VALUE]]
// IR-NOT: simulation.aggregate.extract
// IR: simulation.monitor.changed

// In native storage each flag fills a byte. The compared value still has one
// bit for each flag.
// NATIVE: call {{.*}}@talos_rt_v1_aggregate_export_bitstream
