// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// Each force evaluates once, also on a net select. A release restores
// the underlying drivers (10.6.2).
module top;
  int q[$] = '{1};
  int whole, part, single, continuous_calls;
  wire [7:0] w, y;
  function automatic int drive(const ref int a[$]);
    continuous_calls++;
    return a.size();
  endfunction
  function automatic int full();
    whole++;
    return q.size();
  endfunction
  function automatic int high();
    part++;
    return q.size();
  endfunction
  function automatic bit low();
    single++;
    return q.size() % 2 != 0;
  endfunction

  assign w = drive(q);
  assign y = 8'h08;
  initial begin
    #1 force w = full() + 16;
    force y[7:4] = high();
    force y[0] = low();
    #1 $display("start %h %h %0d %0d %0d %0d", w, y,
                whole, part, single, continuous_calls);
    // CHECK: start 11 19 1 1 1 1
    q.push_back(2);
    #1 $display("change %h %h %0d %0d %0d %0d", w, y,
                whole, part, single, continuous_calls);
    // CHECK-NEXT: change 12 28 2 2 2 2
    release w;
    release y[0];
    release y[7:4];
    $display("release %h %h", w, y);
    // CHECK-NEXT: release 02 08
    q.push_back(3);
    #1 $display("after %h %h %0d %0d %0d %0d", w, y,
                whole, part, single, continuous_calls);
    // CHECK-NEXT: after 03 08 2 2 2 3
  end
endmodule
