// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib -DTOP='"native_eval_vpi_start_deposit"' %S/Inputs/vpi_start_clock_deposit.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full %s %t.so -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 38.36.3: a cbStartOfSimulation callback runs before the
// first time slot. A deposit there on a clock that the generated schedule
// samples, and that has no declaration initializer, sets its initial value;
// the first time slot settles it, and the write succeeds. The clock then
// rises at 10, 20, 30 and 40.

// CHECK: start put=ok clk=1
// CHECK: end cnt=4
module native_eval_vpi_start_deposit;
  bit clk;
  int cnt;
  always #5 clk = ~clk;
  always @(posedge clk) cnt <= cnt + 1;
  initial #47 $finish;
endmodule
