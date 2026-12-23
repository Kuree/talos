// RUN: %target_clang %target_pic -c %S/Inputs/vpi-modport-bit-expression.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full --execution-tier=native -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 25.5.4, 37.7, 37.13: the vpiExpr of the io decl of a modport
// port whose expression is one bit of a variable is that bit. The compiler
// refused such a modport.
interface ifc;
  bit [15:0] bus;
  modport user(input .one(bus[3]), input .all(bus));
endinterface
module reader(ifc.user port);
  always @(posedge port.one) $display("one %b", port.one);
endmodule
module top;
  ifc i();
  reader r(i);
  import "DPI-C" context function void walk();
  initial begin
    #1 i.bus = 16'h005a;
    #1 walk();
  end
endmodule

// CHECK: one 1
// CHECK-NEXT: one: 1 bits = 1, bus [ 3 ]
// CHECK-NEXT: all: 16 bits = 90, bus
