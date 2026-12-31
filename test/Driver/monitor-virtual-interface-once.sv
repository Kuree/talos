// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.3, 25.9: a monitor evaluates its arguments once in a time
// step in which a virtual interface, or the signal of the instance that it
// selects now, changes. A change of another instance is none.
interface bus;
  int d;
endinterface
module top;
  bus x(), y();
  virtual bus v;
  function automatic int log(int value);
    $write("[%0d] ", value);
    return value;
  endfunction
  function automatic int get();
    $write("(%0d) ", v.d);
    return v.d;
  endfunction
  initial begin
    v = x;
    $monitor("%0d %0d %0d", $time, log(v.d), get());
    #1 y.d = 1;
    #1 $display("END 2");
    #1 v = y;
    #1 x.d = 5;
    #1 $display("END 5");
    #1 y.d = 2;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}[0] (0) 0 0 0{{$}}
// CHECK-NEXT: {{^}}END 2{{$}}
// CHECK-NEXT: {{^}}[1] (1) 3 1 1{{$}}
// CHECK-NEXT: {{^}}END 5{{$}}
// CHECK-NEXT: {{^}}[2] (2) 6 2 2{{$}}
// CHECK-NOT: {{.}}
