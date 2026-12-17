// RUN: talos -O0 --execution-tier=bytecode --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 9.6.2: disabling a task ends it and the tasks it enabled;
// execution resumes after the statement that enabled it, in its caller. Here a
// task disables a task in its own call chain, or another process disables a
// task called through a wrapper.

module top;
  int s = 0, w = 0, m = 0, r = 0, rw = 0;
  task automatic inner(); disable outer; endtask
  task automatic outer(); int a[4]; a[1] = 5; inner(); s = a[1]; endtask
  task automatic wrapper(); outer(); w = 1; endtask
  task automatic leaf(); disable deep; endtask
  task automatic middle(); leaf(); m = 1; endtask
  task automatic deep(); middle(); s = 3; endtask
  task static_inner(); disable static_outer; endtask
  task static_outer(); static_inner(); s = 2; endtask
  task automatic remote_outer(); #10 r = 1; endtask
  task automatic remote_wrapper(); remote_outer(); rw = 1; endtask
  initial begin
    outer();
    $display("direct s=%0d", s);
    wrapper();
    $display("wrapped s=%0d w=%0d", s, w);
    deep();
    $display("deep s=%0d m=%0d", s, m);
    static_outer();
    $display("static s=%0d", s);
    remote_wrapper();
    $display("remote r=%0d rw=%0d", r, rw);
  end
  initial #5 disable remote_outer;
endmodule

// CHECK: direct s=0
// CHECK-NEXT: wrapped s=0 w=1
// CHECK-NEXT: deep s=0 m=0
// CHECK-NEXT: static s=0
// CHECK-NEXT: remote r=0 rw=1
