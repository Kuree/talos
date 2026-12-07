// REQUIRES: upf
// RUN: talos -O3 --vpi=off --top=top --upf \
// RUN:   %S/Inputs/upf-assertion-supply.upf %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1801-2018 5.8 (upf.txt:4514–4523) and 6.55
// (upf.txt:12208–12222). Model-local controls are distinct per instance.
// An assertion outside a domain can follow that domain's primary supply.
`timescale 1ns/1ns
module checker_cell #(parameter bit HAS_CHILD = 1)
  (input bit clk, off, good, output int passed, failed);
  if (HAS_CHILD) begin : nested
    powered_cell child();
  end
  check_value: assert property (@(posedge clk) good)
    passed++; else failed++;
endmodule

module powered_cell;
endmodule

module nested_checker;
  always @(posedge $root.top.clk)
    check_inner: assert ($root.top.good)
      $root.top.inner_pass++; else $root.top.inner_fail++;
endmodule

module parent_domain;
  nested_checker inner();
endmodule

module top;
  import UPF::*;
  bit clk, off_a, off_b, good;
  int a_pass, a_fail, b_pass, b_fail, leaf_pass, leaf_fail;
  int supply_pass, supply_fail, inner_pass, inner_fail;
  checker_cell first(clk, off_a, good, a_pass, a_fail);
  checker_cell second(clk, off_b, good, b_pass, b_fail);
  checker_cell #(.HAS_CHILD(0)) leaf_only(clk, off_a, good,
                                         leaf_pass, leaf_fail);
  powered_cell powered();
  parent_domain nested();

  check_supply: assert property (@(posedge clk) good)
    supply_pass++; else supply_fail++;

  task tick(input string label);
    #2 clk = 1;
    #2 clk = 0;
    $write("%s first=%0d/%0d second=%0d/%0d leaf=%0d/%0d",
           label, a_pass, a_fail, b_pass, b_fail, leaf_pass, leaf_fail);
    $display(" supply=%0d/%0d inner=%0d/%0d",
             supply_pass, supply_fail, inner_pass, inner_fail);
  endtask

  initial begin
    good = 1;
    void'(supply_on("/top/VDD"));
    void'(supply_on("/top/VSS", 0.0));
    void'(supply_on("/top/OUTER_VDD"));
    void'(supply_on("/top/INNER_VDD"));
    tick("on");
    good = 0;
    off_a = 1;
    void'(supply_off("/top/VDD"));
    void'(supply_off("/top/INNER_VDD"));
    tick("off");
    good = 1;
    off_a = 0;
    off_b = 1;
    void'(supply_on("/top/VDD"));
    // The inner assertion follows its own primary supply, even now that the
    // outer domain is off (IEEE 1801-2018 6.55, upf.txt:12213–12215).
    void'(supply_off("/top/OUTER_VDD"));
    void'(supply_on("/top/INNER_VDD"));
    tick("restored");
    $finish;
  end
endmodule

// CHECK: on first=1/0 second=1/0 leaf=1/0 supply=1/0 inner=1/0
// CHECK-NEXT: off first=1/0 second=1/1 leaf=1/1 supply=1/0 inner=1/0
// CHECK-NEXT: restored first=2/0 second=1/1 leaf=2/1 supply=2/0 inner=2/0
