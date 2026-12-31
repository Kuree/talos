// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// 9.4.2.2, 15.4.2. Reading num() depends on the receiver and its
// message count. A peek or a put on the other mailbox leaves both alone.
module top;
  mailbox #(int) a = new, b = new, m;
  int value;
  initial #0 forever @* $display("at %0d count %0d", $time, m.num());
  initial begin
    m = a;
    #1 b.put(1);
    #1 a.put(2);
    #1 m = b;
    #1 b.peek(value);
    #1 b.get(value);
    #1 $finish;
  end
endmodule
// CHECK: at 2 count 1
// CHECK-NEXT: at 3 count 1
// CHECK-NEXT: at 5 count 0
