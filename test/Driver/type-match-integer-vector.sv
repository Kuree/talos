// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The implicit range of each predefined integer is [width-1:0] (6.22.1, 6.23).
package vectors;
  typedef bit signed [7:0] B;
  typedef bit signed [15:0] S;
  typedef bit signed [31:0] I;
  typedef bit signed [63:0] L;
  typedef logic signed [31:0] J;
  typedef logic [63:0] T;
  typedef byte Byte;
  typedef Byte [1:0] Pair;
  typedef bit signed [1:0][7:0] Bits;
  typedef byte Bytes[2];
  typedef B Elements[2];
  typedef logic [0:0] One;
  typedef bit signed [0:7] Reverse;
  typedef bit signed [8:1] Shift;
  typedef bit [7:0] Unsigned;
  typedef logic signed [7:0] Four;
endpackage

module top;
  import vectors::*;
  initial begin
    // CHECK: equal 111111
    $display("equal %b%b%b%b%b%b", type(byte) == type(B),
             type(shortint) == type(S), type(int) == type(I),
             type(longint) == type(L), type(integer) == type(J),
             type(time) == type(T));
    // CHECK-NEXT: arrays 111
    $display("arrays %b%b%b", type(Pair) == type(Bits),
             type(Bytes) == type(Elements), type(logic) == type(One));
    // CHECK-NEXT: different 0000
    $display("different %b%b%b%b", type(byte) == type(Reverse),
             type(byte) == type(Shift), type(byte) == type(Unsigned),
             type(byte) == type(Four));
    // CHECK-NEXT: byte shortint int longint integer time
    case (type(B))
      type(byte): $write("byte ");
    endcase
    case (type(S))
      type(shortint): $write("shortint ");
    endcase
    case (type(I))
      type(int): $write("int ");
    endcase
    case (type(L))
      type(longint): $write("longint ");
    endcase
    case (type(J))
      type(integer): $write("integer ");
    endcase
    case (type(T))
      type(time): $write("time");
    endcase
    $display("");
    $finish(0);
  end
endmodule
