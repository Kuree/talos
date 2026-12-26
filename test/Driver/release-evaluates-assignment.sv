// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 10.6.2: the release of a variable that a continuous assignment
// drives evaluates the assignment again. Its value may have changed without an
// event, as that of $time or of a function that counts its calls.

module child(output int out);
  assign out = $time;
endmodule

module top;
  bit data;
  int with_time, only_time, counted, calls, late, plain;
  int through_port;
  assign with_time = data + $time;
  assign only_time = $time;
  assign counted = count(data);
  assign #2 late = $time;
  assign plain = data + 1;
  child unit(through_port);
  function automatic int count(bit value); return ++calls; endfunction

  initial begin
    #1 force with_time = 99; force only_time = 99; force counted = 99;
    force late = 99; force plain = 99; force unit.out = 99;
    #1 data = 1;
    #1 release with_time; release only_time; release counted; release late;
    release plain; release unit.out;
    #1 $display("%0d %0d %0d %0d %0d", with_time, only_time, counted, calls, plain);
    $display("%0d %0d", through_port, late);
    #2 $display("%0d %0d %0d", late, with_time, calls);
    // A release without a force reestablishes the assignment as well.
    release only_time;
    #1 $display("%0d", only_time);
  end
endmodule

// CHECK: 4 3 3 3 2
// CHECK-NEXT: 3 0
// CHECK-NEXT: 3 4 3
// CHECK-NEXT: 6
