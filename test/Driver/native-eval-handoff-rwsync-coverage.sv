// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib -DTOP='"native_eval_handoff_rwsync_coverage"' -DRWSYNC_AT=9 %S/Inputs/native_eval_handoff_force.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full --coverage=line %s %t.so -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 38.36.2, 4.4.3.4, 10.4.2: a cbReadWriteSynch callback runs
// in Post-NBA and reads the values after the slot's Active work and its NBA
// updates. Under a VPI force with coverage, the generated owners' writes, the
// NBAs committed at t=3 and t=9 included, must reach the runtime's planes the
// callback reads.
module native_eval_handoff_rwsync_coverage;
  logic [7:0] cnt = 0, a = 0, d = 0, f = 0;
  logic go = 0;
  initial begin #3 go = 1; #3 go = 0; #3 go = 1; end
  always @(posedge go) begin
    cnt = cnt + 8'd1;
    a <= cnt;
    if (cnt == 8'd2) d = 8'd5;
  end
  initial #20 $finish;
  final $display("final cnt=%0d a=%0d d=%0d", cnt, a, d);
endmodule

// CHECK: rwsync t=9 cnt=2 a=2 d=5 f=9
// CHECK: final cnt=2 a=2 d=5
