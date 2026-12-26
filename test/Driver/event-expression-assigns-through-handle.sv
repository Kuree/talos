// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3: an event expression or a wait condition that
// assigns to a member of an object reads the handle that selects the object. A
// change of the handle evaluates it again, here so that it assigns to another
// object and becomes true.

class Box;
  bit value, array[], keyed[int], fixed[2];
  struct { bit field; bit other; } record;
  Box next;
  event bell;
endclass

interface Bus; Box box; endinterface

module top;
  Box first = new, to[11];
  Box by_member = first, by_field = first, by_element = first, by_array = first;
  Box by_key = first, by_concat = first, by_output = first, by_bell = first;
  Box by_wait = first, outer = new, handles[1];
  Bus one();
  virtual Bus bus = one;
  int bells, woken;

  function automatic void set(output bit result); result = 1; endfunction

  function automatic bit member(); by_member.value = 1; return to[0].value; endfunction
  function automatic bit field(); by_field.record.field = 1; return to[1].record.field; endfunction
  function automatic bit element(); by_element.fixed[1] = 1; return to[2].fixed[1]; endfunction
  function automatic bit array(); by_array.array = new[2]; return to[3].array.size() == 2; endfunction
  function automatic bit key(); by_key.keyed[3] = 1; return to[4].keyed.size() == 1; endfunction
  function automatic bit concat(); {by_concat.value, by_concat.fixed[0]} = 2'b11; return to[5].value; endfunction
  function automatic bit out(); set(by_output.value); return to[6].value; endfunction
  function automatic bit bell(); ->by_bell.bell; return ++bells == 2; endfunction
  function automatic bit waits(); by_wait.value = 1; return to[7].value; endfunction
  function automatic bit selected(); handles[0].value = 1; return to[8].value; endfunction
  function automatic bit nested(); outer.next.value = 1; return to[9].value; endfunction
  function automatic bit through_bus(); bus.box.value = 1; return to[10].value; endfunction

  initial begin #1 @(posedge member()); woken++; $display("member"); end
  initial begin #1 @(posedge field()); woken++; $display("field"); end
  initial begin #1 @(posedge element()); woken++; $display("element"); end
  initial begin #1 @(posedge array()); woken++; $display("array"); end
  initial begin #1 @(posedge key()); woken++; $display("key"); end
  initial begin #1 @(posedge concat()); woken++; $display("concat"); end
  initial begin #1 @(posedge out()); woken++; $display("output"); end
  initial begin #1 @(posedge bell()); woken++; $display("bell"); end
  initial begin #1 wait (waits()); woken++; $display("wait"); end
  initial begin #1 @(posedge selected()); woken++; $display("selected"); end
  initial begin #1 @(posedge nested()); woken++; $display("nested"); end
  initial begin #1 @(posedge through_bus()); woken++; $display("bus"); end

  initial begin
    foreach (to[i]) to[i] = new;
    outer.next = first;
    handles[0] = first;
    one.box = first;
    #2 $display("before %0d", woken);
    by_member = to[0];
    by_field = to[1];
    by_element = to[2];
    by_array = to[3];
    by_key = to[4];
    by_concat = to[5];
    by_output = to[6];
    by_bell = to[7];
    by_wait = to[7];
    handles[0] = to[8];
    outer.next = to[9];
    one.box = to[10];
    #1 $display("woken %0d", woken);
    $finish(0);
  end
endmodule

// CHECK: before 0
// CHECK-DAG: member
// CHECK-DAG: field
// CHECK-DAG: element
// CHECK-DAG: array
// CHECK-DAG: key
// CHECK-DAG: concat
// CHECK-DAG: output
// CHECK-DAG: bell
// CHECK-DAG: wait
// CHECK-DAG: selected
// CHECK-DAG: nested
// CHECK-DAG: bus
// CHECK: woken 12
