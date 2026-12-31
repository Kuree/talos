// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vpir && %t.vpir | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif && %t.vpif | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 21.2.1.4, 21.2.3, 21.3.3: a literal consumed by %s is data,
// not a new format string, so a later %v still reads net strength and a
// consumed "%v" does not turn a later %b into a strength read.
module top;
  wire w1, w2, w3, w4;
  bit en1, en2, en3, en4;
  assign (pull1, pull0) w1 = 1'b1;
  assign (strong1, strong0) w1 = en1 ? 1'b1 : 1'bz;
  assign (pull1, pull0) w2 = 1'b1;
  assign (strong1, strong0) w2 = en2 ? 1'b1 : 1'bz;
  assign (pull1, pull0) w3 = 1'b1;
  assign (strong1, strong0) w3 = en3 ? 1'b1 : 1'bz;
  assign (pull1, pull0) w4 = 1'b1;
  assign (strong1, strong0) w4 = en4 ? 1'b1 : 1'bz;

  function automatic string sw1();
    string s;
    $swrite(s, "%s %v", "foo", w1);
    return s;
  endfunction

  function automatic string sw2();
    string s;
    $swrite(s, "%s %v", "%b", w2);
    return s;
  endfunction

  function automatic string sw3();
    string s;
    $swrite(s, "%s %b", "%v", w3);
    return s;
  endfunction

  function automatic string sw4();
    string s;
    $swrite(s, "%s", "ok", "%v", w4);
    return s;
  endfunction

  initial begin
    $monitor("%0d %s | %s | %s | %s", $time, sw1(), sw2(), sw3(), sw4());
    #1 en1 = 1;
    #1 en2 = 1;
    #1 en3 = 1;
    #1 en4 = 1;
    #1 en1 = 0;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}0 foo Pu1 | %b Pu1 | %v 1 | okPu1{{$}}
// CHECK-NEXT: {{^}}1 foo St1 | %b Pu1 | %v 1 | okPu1{{$}}
// CHECK-NEXT: {{^}}2 foo St1 | %b St1 | %v 1 | okPu1{{$}}
// CHECK-NEXT: {{^}}4 foo St1 | %b St1 | %v 1 | okSt1{{$}}
// CHECK-NEXT: {{^}}5 foo Pu1 | %b St1 | %v 1 | okSt1{{$}}
// CHECK-NOT: {{.}}
