// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

module top;
  typedef bit signed [7:0] V;
  typedef bit signed S;
  typedef S [7:0] A;
  typedef byte unsigned U;
  typedef A [1:0] PA;
  typedef U [1:0] PU;
  typedef byte B;
  typedef B [1:0] PB;

  typedef logic signed L;
  typedef L [63:0] T;
  typedef T [2:0] Wide;
  typedef time Time;
  typedef Time [2:0] Times;
  typedef Wide Queue[$];
  typedef Times Other[$];

  // A matches V by its elements and U by its own sign (6.22.1 e, f).
  initial begin
    // CHECK: scalar 1101
    $display("scalar %b%b%b%b", type(A) == type(V), type(V) === type(byte),
             type(A) == type(byte), type(U) == type(A));
    // CHECK-NEXT: pairs 1111
    $display("pairs %b%b%b%b", type(PA) == type(PU), type(PU) === type(PA),
             type(PB) != type(PA), type(PA) !== type(PB));
    // CHECK-NEXT: unsigned
    case (type(A))
      type(byte): $display("signed");
      type(U): $display("unsigned");
    endcase
    // CHECK-NEXT: pair
    case (type(PA))
      type(PB): $display("wrong %b", type(B) == type(U));
      type(PU): $display("pair");
    endcase
    // CHECK-NEXT: time 11
    case (type(Other))
      type(Queue): $display("time %b%b", type(T) == type(time),
                            type(Wide) == type(Times));
    endcase
    $finish(0);
  end
endmodule
