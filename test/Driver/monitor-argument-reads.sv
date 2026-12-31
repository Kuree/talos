// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.3: a change of either queue evaluates the whole list
// once, including on the first wait. Neither changes a displayed value.
module top;
  int q[$] = '{1}, r[$] = '{10};
  function automatic bit trace(int x);
    $display("read %0d", x);
    return x[0];
  endfunction
  initial begin
    $monitor("value %b %b", trace(q[0]), trace(r[0]));
    #1 q[0] = 3;
    #1 r[0] = 12;
    #1 $display("done");
  end
endmodule

// CHECK: read 1
// CHECK-NEXT: read 10
// CHECK-NEXT: value 1 0
// CHECK-NEXT: read 3
// CHECK-NEXT: read 10
// CHECK-NEXT: read 3
// CHECK-NEXT: read 12
// CHECK-NEXT: done
