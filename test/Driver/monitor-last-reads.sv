// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A comparison can stop reading an object even when its result is unchanged.
// The write at time 2 then leaves the monitor asleep (IEEE 1800-2023 21.2.3).
module top;
  bit enabled = 1;
  class C;
    int x;
    function int read(bit en);
      $display("read at %0d", $time);
      if (en)
        return x;
      return 0;
    endfunction
  endclass
  C p = new;
  initial begin
    $monitor("value %0d", p.read(enabled));
    #1 enabled = 0;
    #1 p.x = 2;
    #1 enabled = 1;
    #1 $finish(0);
  end
endmodule

// CHECK: read at 0
// CHECK-NEXT: value 0
// CHECK-NEXT: read at 1
// CHECK-NEXT: read at 3
// CHECK-NEXT: value 2
