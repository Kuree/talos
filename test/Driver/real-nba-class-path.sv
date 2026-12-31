// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// Compare the selected value even when the NBA names a property through
// a fixed array and a structure. An identical NaN is unchanged (6.12, 9.4.2).
module top;
  typedef struct { int tag; real x; } Sample;
  class Box;
    Sample samples[2];
  endclass
  Box box = new;
  int count;
  bit enabled;
  real nan = $bitstoreal(64'h7ff8000000000001);
  initial begin
    #1;
    forever @(box.samples[1].x iff enabled) count++;
  end
  initial begin
    #2 box.samples[1].x <= nan;
    #1 enabled = 1;
    #1 box.samples[1].x <= nan;
    #1 $display("field %0d", count);
    // CHECK: field 0
    box.samples[1] <= #2 '{0, nan};
    #3 $display("element %0d %h", count, $realtobits(box.samples[1].x));
    // CHECK-NEXT: element 0 7ff8000000000001
  end
endmodule
