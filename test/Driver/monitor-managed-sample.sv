// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t.opt && %t.opt | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.3. The same call supplies the value to compare,
// the value to print and the object and queue for the next wait.
module top;
  class C;
    int x;
    function int read(int offset);
      $display("read %0d + %0d", x, offset);
      return x + offset;
    endfunction
  endclass
  C a = new, b = new, p;
  int q[$] = '{1};
  initial begin
    p = a;
    b.x = 2;
    $monitor("value %0d", p.read(q[0]));
    #1 q[0] = 3;
    #1 p = b;
    #1 a.x = 9;
    #1 b.x = 4;
    #1 $finish(0);
  end
endmodule

// CHECK: read 0 + 1
// CHECK-NEXT: value 1
// CHECK-NEXT: read 0 + 3
// CHECK-NEXT: value 3
// CHECK-NEXT: read 2 + 3
// CHECK-NEXT: value 5
// CHECK-NEXT: read 4 + 3
// CHECK-NEXT: value 7
// CHECK-NOT: read
