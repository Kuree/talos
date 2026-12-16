// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3: a wait condition reading the count of a
// mailbox is evaluated again when a message is put or taken, also for an
// object of a class that extends mailbox.

class counted extends mailbox #(int);
  function new(); super.new(); endfunction
endclass

module top;
  mailbox #(int) plain = new;
  counted derived = new;
  int v;
  initial begin
    #1 wait (plain.num() > 0);
    $display("%0t plain %0d", $time, plain.num());
  end
  initial begin
    #1 wait (derived.num() > 0);
    $display("%0t derived %0d", $time, derived.num());
    wait (derived.num() == 0);
    $display("%0t derived empty", $time);
  end
  initial begin
    #5 plain.put(1);
    #1 derived.put(2);
    #2 derived.get(v);
    #2 $finish;
  end
endmodule

// CHECK: 5 plain 1
// CHECK-NEXT: 6 derived 1
// CHECK-NEXT: 8 derived empty
