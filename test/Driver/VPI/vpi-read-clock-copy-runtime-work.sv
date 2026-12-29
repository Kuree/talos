// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/watch.c -I%resource_dir/include -o %t/watch.so
// RUN: talos --std=1800-2023 -O3 --vpi=read %t/top.sv %t/watch.so -o %t/sim_read
// RUN: %t/sim_read | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --vpi=full %t/top.sv %t/watch.so -o %t/sim_full
// RUN: %t/sim_full | FileCheck %s

// IEEE 1800-2023 4.4-4.5, 14.11, 15.3-15.5, 16.4, 21.2.2, 38.36.1: a VPI
// value-change callback on a clock port copy or clock-driven variable must not
// delay ##0, semaphore/mailbox get, nonblocking events (->>), assert #0,
// $strobe, or Active-before-NBA region ordering past the current time slot.

// CHECK: M5 5 q=0
// CHECK-NEXT: E5
// CHECK-NEXT: Q5
// CHECK-NEXT: A5
// CHECK-NEXT: S5
// CHECK-NEXT: M15 15 q=1
// CHECK-NEXT: E15
// CHECK-NEXT: Q15
// CHECK-NEXT: A15
// CHECK-NEXT: S15
// CHECK-NEXT: M25 25 q=2
// CHECK-NEXT: E25
// CHECK-NEXT: Q25
// CHECK-NEXT: A25
// CHECK-NEXT: S25
// CHECK-NOT: {{.}}

//--- watch.c
#include <vpi_user.h>

static PLI_INT32 on_change(p_cb_data cb) {
  (void)cb;
  return 0;
}

static void watch(const char *name) {
  static s_vpi_time t = {.type = vpiSimTime};
  static s_vpi_value v = {.format = vpiIntVal};
  s_cb_data w = {.reason = cbValueChange,
                 .cb_rtn = on_change,
                 .obj = vpi_handle_by_name((PLI_BYTE8 *)name, 0),
                 .time = &t,
                 .value = &v};
  if (!w.obj || !vpi_register_cb(&w))
    vpi_printf("vpi_attach_failed %s\n", name);
}

static PLI_INT32 attach(p_cb_data cb) {
  (void)cb;
  watch("top.u_clk.cp");
  watch("top.u_work.cp");
  return 0;
}

static void setup(void) {
  s_cb_data s = {.reason = cbStartOfSimulation, .cb_rtn = attach};
  vpi_register_cb(&s);
}

void (*vlog_startup_routines[])(void) = {setup, 0};

//--- top.sv
`timescale 1ns/1ns
module clk_leaf(input var bit cp);
  default clocking ev @(posedge cp); endclocking
  event e;
  initial begin
    #1;
    repeat (3) begin
      @(posedge cp);
      ->> e;
      ##0;
      $display("Q%0d", $time);
    end
  end
  initial begin
    #1;
    repeat (3) begin
      @(e);
      $display("E%0d", $time);
    end
  end
endmodule

module work_leaf(input bit c);
  bit cp;
  semaphore s = new(0);
  mailbox #(int) m = new;
  int q, a, b, x;
  always @(posedge c) begin
    cp = ~cp;
    s.put();
    void'(m.try_put(1));
    assert #0 (c) $display("A%0d", $time);
    $strobe("S%0d", $time);
  end
  always @(posedge c) q <= q + 1;
  initial begin
    #1;
    repeat (3) begin
      s.get();
      a = $time;
      m.get(x);
      b = $time;
      $display("M%0d %0d q=%0d", a, b, q);
    end
  end
endmodule

module top;
  bit c;
  always #5 c = ~c;
  clk_leaf u_clk(c);
  work_leaf u_work(c);
  initial begin #37; @(posedge c); #0; end
  initial #32 $finish(0);
endmodule
