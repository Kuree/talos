// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Follow the property the function reads, also after the object changes (10.6).
class Item;
  int value, other;
  function int get();
    return value;
  endfunction
endclass

module top;
  Item obj, old;
  int calls, d;
  function automatic int read_item();
    calls++;
    return obj.get();
  endfunction

  initial begin
    obj = new;
    obj.value = 1;
    assign d = read_item();
    #1 $display("start %0d %0d", d, calls);
    // CHECK: start 1 1
    obj.value = 2;
    #1 $display("property %0d %0d", d, calls);
    // CHECK-NEXT: property 2 2
    old = obj;
    obj = new;
    #1 $display("replace %0d %0d", d, calls);
    // CHECK-NEXT: replace 0 3
    old.value = 3;
    obj.other = 4;
    #1 $display("unread %0d %0d", d, calls);
    // CHECK-NEXT: unread 0 3
    obj.value = 5;
    #1 $display("new property %0d %0d", d, calls);
    // CHECK-NEXT: new property 5 4
  end
endmodule
