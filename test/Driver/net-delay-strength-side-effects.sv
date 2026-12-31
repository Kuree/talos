// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.read && %t.read | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// A strength-only change on a delayed net schedules with the net's delay and
// evaluates any delay expression independently of %v or VPI (IEEE 1800-2023
// 13.4.1, 13.4.2, 28.16).

`timescale 1ns/1ns
module top;
  bit en = 0, d = 1, fin_en = 0;
  int lag = 2;

  function automatic int auto_latency(input int x);
    static int saved;
    if (x > 0) saved = x;
    return saved;
  endfunction

  function int static_latency(input int x);
    if (x > 0) static_latency = x;
    else static_latency = static_latency;
  endfunction

  wire #(auto_latency(lag)) n_auto;
  wire #(static_latency(lag)) n_static;
  wire #5 n_const;
  assign (weak0, weak1) n_auto = d;
  assign (strong0, strong1) n_auto = en ? d : 1'bz;
  assign (weak0, weak1) n_static = d;
  assign (strong0, strong1) n_static = en ? d : 1'bz;
  assign (weak0, weak1) n_const = 1'b1;
  assign (strong0, strong1) n_const = fin_en ? 1'b1 : 1'bz;

  initial begin
    #10 lag = 7; en = 1;
    #10 lag = 0; d = 0;
    #3 $display("23 %b%b delay=%0d/%0d", n_auto, n_static,
                auto_latency.saved, static_latency(0));
    #5 $display("28 %b%b delay=%0d/%0d", n_auto, n_static,
                auto_latency.saved, static_latency(0));
    #2 fin_en = 1;
  end

  initial begin
    #8 @(auto_latency.saved) $display("saved %0d", $time);
  end
  initial begin
    #8 @(n_auto) $display("auto %0d", $time);
  end
  initial begin
    #8 @(n_static) $display("static %0d", $time);
  end
  final $display("end %0d %b", $time, n_const);
endmodule

// CHECK:      saved 10
// CHECK-NEXT: 23 11 delay=7/7
// CHECK-DAG:  auto 27
// CHECK-DAG:  static 27
// CHECK-NEXT: 28 00 delay=7/7
// CHECK-NEXT: end 35 1
