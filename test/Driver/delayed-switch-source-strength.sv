// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.read && %t.read | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// A delayed net read by switches delays strength-only transitions like any
// other transition: two drivers changing in one step show no intermediate
// strength and emit no extra $monitor line, a strength pulse shorter than the
// net delay is rejected, and a sustained strength change reaches downstream
// switches only when the net delay expires (IEEE 1800-2023 21.2.1.4, 28.16).

`timescale 1ns/1ns
module top;
  // 1. Two drivers changing in one step on a delayed net read by nmos / tran.
  bit a = 1, b = 0;
  wire #5 src, loop_src;
  wire out_mos, out_tran;
  assign (strong0, strong1) src = a ? 1'b1 : 1'bz;
  assign (strong0, strong1) src = b ? 1'b1 : 1'bz;
  assign (pull0, pull1) src = 1'b1;
  nmos (out_mos, src, 1'b1);

  assign (strong0, strong1) loop_src = a ? 1'b1 : 1'bz;
  assign (strong0, strong1) loop_src = b ? 1'b1 : 1'bz;
  assign (pull0, pull1) loop_src = 1'b1;
  tran (loop_src, out_tran);

  // 2. Sustained strength change and rejected short strength pulse across
  //    nmos, nmos #1, and tran with a competing pull0 on the output.
  bit hi = 0;
  wire #5 psrc, tsrc;
  wire pm, pd, pt;
  assign (weak0, weak1) psrc = 1'b1;
  assign (strong0, strong1) psrc = hi ? 1'b1 : 1'bz;
  nmos (pm, psrc, 1'b1);
  nmos #1 (pd, psrc, 1'b1);
  assign (pull0, pull1) pm = 1'b0;
  assign (pull0, pull1) pd = 1'b0;

  assign (weak0, weak1) tsrc = 1'b1;
  assign (strong0, strong1) tsrc = hi ? 1'b1 : 1'bz;
  tran (tsrc, pt);
  assign (pull0, pull1) pt = 1'b0;

  int flips = 0;
  always @(pm or pd or pt)
    if ($time > 8) begin
      flips++;
      $display("E %0d pm=%b pd=%b pt=%b", $time, pm, pd, pt);
    end

  initial begin
    #7 $monitor("M %0d src=%v/%v loop=%v/%v", $time, src, out_mos, loop_src,
                out_tran);
    #1 a = 0;
    #0 $display("MID %0d src=%v/%v loop=%v/%v", $time, src, out_mos, loop_src,
                out_tran);
    b = 1;
    #2 $display("D %0d src=%v/%v loop=%v/%v", $time, src, out_mos, loop_src,
                out_tran);
    // Short strength pulse (2 < 5): rejected with zero downstream flips.
    hi = 1;
    #2 hi = 0;
    #6 $display("P %0d flips=%0d pm=%b pd=%b pt=%b", $time, flips, pm, pd, pt);
    // Sustained strength rise: psrc/tsrc deliver St1 at 18+5=23; pd at 24.
    hi = 1;
    #4 $display("W %0d pm=%b pd=%b pt=%b", $time, pm, pd, pt);
    #3 $display("A %0d pm=%b pd=%b pt=%b", $time, pm, pd, pt);
    // Sustained strength fall: psrc/tsrc deliver We1 at 25+5=30; pd at 31.
    hi = 0;
    #4 $display("W2 %0d pm=%b pd=%b pt=%b", $time, pm, pd, pt);
    #3 $display("A2 %0d pm=%b pd=%b pt=%b", $time, pm, pd, pt);
  end
endmodule

// CHECK:      M 7 src=St1/St1 loop=St1/St1
// CHECK-NEXT: MID 8 src=St1/St1 loop=St1/St1
// CHECK-NEXT: D 10 src=St1/St1 loop=St1/St1
// CHECK-NEXT: P 18 flips=0 pm=0 pd=0 pt=0
// CHECK-NEXT: W 22 pm=0 pd=0 pt=0
// CHECK-NEXT: E 23 pm=1 pd=0 pt=1
// CHECK-NEXT: E 24 pm=1 pd=1 pt=1
// CHECK-NEXT: A 25 pm=1 pd=1 pt=1
// CHECK-NEXT: W2 29 pm=1 pd=1 pt=1
// CHECK-NEXT: E 30 pm=0 pd=1 pt=0
// CHECK-NEXT: E 31 pm=0 pd=0 pt=0
// CHECK-NEXT: A2 32 pm=0 pd=0 pt=0
// CHECK-NOT:  M 8
