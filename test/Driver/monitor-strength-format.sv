// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 21.2.1.4, 21.2.3, 21.3.3: only a %v conversion (including a
// run-time format that selects %v and $swrite) reads a net's strength.
module top;
  wire w1, w2;
  bit en1, en2;
  string fmt = "%b";
  assign (pull1, pull0) w1 = 1'b1;
  assign (strong1, strong0) w1 = en1 ? 1'b1 : 1'bz;
  assign (pull1, pull0) w2 = 1'b1;
  assign (strong1, strong0) w2 = en2 ? 1'b1 : 1'bz;

  function automatic string sw();
    string s;
    $swrite(s, "%v", w2);
    return s;
  endfunction

  function automatic string mark(string text);
    $write("!");
    return text;
  endfunction

  initial begin
    $monitor("%0d %s %s %s", $time, mark($sformatf("%b", w1)),
             $sformatf(fmt, w1), sw());
    #1 en1 = 1;
    #1 fmt = "%v";
    #1 en1 = 0;
    #1 fmt = "%b";
    #1 en1 = 1;
    #1 en2 = 1;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}!0 1 1 Pu1{{$}}
// CHECK-NEXT: {{^}}!2 1 St1 Pu1{{$}}
// CHECK-NEXT: {{^}}!3 1 Pu1 Pu1{{$}}
// CHECK-NEXT: {{^}}!4 1 1 Pu1{{$}}
// CHECK-NEXT: {{^}}!6 1 1 St1{{$}}
// CHECK-NOT: {{.}}
