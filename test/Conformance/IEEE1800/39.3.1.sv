// CLAUSE: named assertion lookup, design and instance inventories
// SINCE: 0.1.0
// RUN: %clang -c -fPIC %S/Inputs/39.3.1/vpi_lookup.c -I%resource_dir/include -o %t.helper0.o
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --vpi=full -O3 --execution-tier=%tier %s %t.helper0.o -o %t.exe
// RUN: %t.exe
// CHECK-DAG: {{^PASS$}}

`timescale 1ns/1ns
package checks;
  function int run();
    assert (1'b1);
    return 1;
  endfunction
endpackage

module child;
  bit clk;
  check_child: assert property (@(posedge clk) 1'b1);
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  check_one: assert property (@(posedge clk) 1'b1);
  cover property (@(posedge clk) 1'b1);
  if (1) begin : g
    assume property (@(posedge clk) 1'b1);
    initial assert (1'b1);
    child u();
  end
  import "DPI-C" context function int c37_find(input string name);
  initial begin
    if (!checks::run()) $fatal(1, "package assertion");
    immediate_site: assert (clk == 0);
    call_site: assert (checks::run());
    begin : explicit_block
      assert property (@(posedge clk) 1'b1);
    end
    if (!c37_find("top.check_one")) $fatal(1, "assertion discovery");
    $display("PASS");
    $finish;
  end
endmodule
