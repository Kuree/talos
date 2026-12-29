// RUN: talos -O3 --native-scheduler=eval %s -o %t.eval && %t.eval | FileCheck %s
// RUN: talos -O3 --native-scheduler=eval --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s
// RUN: talos -O0 --native-scheduler=eval %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --native-scheduler=eval -DOBSERVE %s -o %t.obs && %t.obs | FileCheck %s --check-prefix=OBS

// IEEE 1800-2023 15.5.2, 15.5.4: a named-event trigger before @(...) or
// wait_order(...) in the same process does not wake that wait, and named-event
// synchronization across processes is runtime-owned under --native-scheduler=eval.

module top;
`ifdef OBSERVE
  bit en = 0;
  int or_got = 0, iff_got = 0;
  event e_or1, e_or2, e_iff;

  initial begin
    -> e_or1;
    @(e_or1 or e_or2) or_got = 1;
  end
  initial begin
    -> e_iff;
    @(e_iff iff en) iff_got = 1;
  end
  initial begin
    #1 -> e_or2;
    #1 -> e_iff;
    #1 en = 1;
    #1 -> e_iff;
    #1 $display("or=%0d iff=%0d", or_got, iff_got);
    // OBS: or=1 iff=1
    $finish(0);
  end
`else
  bit clk = 0;
  int q = 0, single_got = 0, wo_got = 0, pair_got = 0;
  event e, e_wo1, e_wo2, e_pair;

  always #5 clk = !clk;
  always @(posedge clk) q <= q + 1;

  initial begin
    -> e;
    @(e) single_got = 1;
  end
  initial #0 -> e;

  initial begin
    -> e_wo1;
    wait_order(e_wo1, e_wo2) wo_got = 1;
  end

  initial begin
    -> e_pair;
    @(e_pair) pair_got <= pair_got + 1;
  end
  initial begin
    -> e_pair;
    @(e_pair) pair_got <= pair_got + 1;
  end

  initial begin
    #1 -> e_wo2;
    #1 -> e_pair;
    #10 $display("single=%0d wo=%0d pair=%0d q=%0d",
                 single_got, wo_got, pair_got, q);
    // CHECK: single=1 wo=1 pair=2 q=1
    $finish(0);
  end
`endif
endmodule
