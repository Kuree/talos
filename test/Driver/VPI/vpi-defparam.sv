// RUN: timeout 600 %target_clang %target_pic -c %S/Inputs/vpi-defparam.c -I%resource_dir/include -o %t.o
// RUN: timeout 600 talos --top=top --vpi=full --execution-tier=bytecode -O0 %s %t.o -o %t.exe
// RUN: timeout 300 %t.exe | FileCheck %s --match-full-lines

// CHECK: defparams=1 same-target=1 add=1 rhs=19 values=3,5

module leaf #(parameter logic [3:0] P = 1);
endmodule

module middle;
  leaf #(.P(5)) u();
endmodule

module top;
  localparam int BASE = 17;
  middle m(), n();
  defparam m.u.P = BASE + 2;

  import "DPI-C" context function void probe();
  initial begin
    probe();
    $finish;
  end
endmodule
