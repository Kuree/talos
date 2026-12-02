// RUN: %target_clang %target_pic -c %S/Inputs/vpi-named-event-put.c \
// RUN:   -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

// IEEE 1800-2023 38.34: vpi_put_value on a named event toggles it and ignores
// value_p, which may be NULL. A value used to be decoded as event storage and
// crash; NULL was refused. A delay mode schedules the toggle: it does not
// happen at the put, but one time unit later. Scheduled toggles are events
// that vpiReturnEvent returns and vpiCancelEvent removes; a vpiInertialDelay
// put removes the toggles already scheduled on the same event ("All scheduled
// events on the object shall be removed before this event is scheduled"), so
// e toggles at t=9 only and ea[1] at t=8 only. A class object's event takes
// vpiNoDelay puts only.
module top;
  class C;
    event ev;
  endclass
  C c = new;
  event e, ea [2];
  int hits, element_hits;
  always @(e) hits++;
  always @(ea[1]) element_hits++;
  import "DPI-C" context function void put_null();
  import "DPI-C" context function void put_int();
  import "DPI-C" context function void put_element();
  import "DPI-C" context function void put_delayed();
  import "DPI-C" context function void put_scheduled();
  import "DPI-C" context function void put_class_event();
  initial begin
    #1 put_null();
    #1 $display("hits=%0d", hits);
    put_int();
    #1 $display("hits=%0d", hits);
    put_element();
    #1 $display("element_hits=%0d", element_hits);
    put_delayed();
    $display("hits=%0d", hits);
    #2 $display("hits=%0d", hits);
    put_scheduled();
    #2 $display("t=8 hits=%0d element_hits=%0d", hits, element_hits);
    #2 $display("t=10 hits=%0d element_hits=%0d", hits, element_hits);
    put_class_event();
  end
endmodule

// CHECK: null error=none
// CHECK-NEXT: hits=1
// CHECK-NEXT: int error=none
// CHECK-NEXT: hits=2
// CHECK-NEXT: element error=none
// CHECK-NEXT: element_hits=1
// CHECK-NEXT: delayed error=none
// CHECK-NEXT: hits=2
// CHECK-NEXT: hits=3
// CHECK-NEXT: cancel error=none
// CHECK-NEXT: inertial error=none
// CHECK-NEXT: element scheduled=0,1
// CHECK-NEXT: t=8 hits=3 element_hits=1
// CHECK-NEXT: t=10 hits=4 element_hits=2
// CHECK-NEXT: class error=a class object's named event takes vpiNoDelay puts only
