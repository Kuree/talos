// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 8.12, 21.2.1.6, 21.2.3. Compare object identities even
// while displaying an array. A property write leaves the handle alone.
module top;
  class C;
    int x;
  endclass
  C a = new, b = new, h;
  bit mem[2];
  initial begin
    $monitor("%0d %p %p", $time, h, mem);
    #1 mem[1] = 1;
    #1 h = a;
    #1 h = b;
    #1 b.x = 1;
    #1 h = null;
    #1 $finish(0);
  end
endmodule

// CHECK: 0 null '{0, 0}
// CHECK-NEXT: 1 null '{0, 1}
// CHECK-NEXT: 2 class@1 '{0, 1}
// CHECK-NEXT: 3 class@2 '{0, 1}
// CHECK-NEXT: 5 null '{0, 1}
