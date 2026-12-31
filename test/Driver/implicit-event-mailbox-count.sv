// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The mailbox variable changes once. Changes in the message count are silent.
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
    #1 $finish(0);
  end
endmodule
// CHECK-NOT: {{.}}
// CHECK: at 3 count 1
// CHECK-NOT: at
