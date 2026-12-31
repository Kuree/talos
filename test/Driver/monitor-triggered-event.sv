// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 15.5.3, 21.2.3: the triggered state of an event lasts to the
// end of the time step, so it changes in the step of the trigger and in the next
// one, which is at 6 for the trigger at 3. An event that nothing triggers does
// not change, and the list isn't evaluated for it.
module top;
  class Holder;
    event e;
    function bit get();
      return e.triggered;
    endfunction
  endclass
  event e, other[2];
  Holder h = new;
  int index;
  function automatic bit read();
    $display("read");
    return e.triggered;
  endfunction
  initial begin
    $monitor("%0d: %b", $time, read());
    $fmonitor(1, "%0d: element %b method %b", $time, other[index].triggered,
              h.get());
    #3 -> e;
    #3 -> other[0];
    #1 -> h.e;
    #1 -> other[1];
    #2 index = 1;
    #1 -> other[1];
    #3 $finish(0);
  end
endmodule

// CHECK: read
// CHECK-NEXT: 0: 0
// CHECK-NEXT: 0: element 0 method 0
// CHECK-NEXT: read
// CHECK-NEXT: 3: 1
// CHECK-NEXT: read
// CHECK-NEXT: 6: 0
// CHECK-NEXT: 6: element 1 method 0
// CHECK-NEXT: 7: element 0 method 1
// CHECK-NEXT: 8: element 0 method 0
// CHECK-NEXT: 11: element 1 method 0
// CHECK-NOT: read
