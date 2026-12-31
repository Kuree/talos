// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The writes reach only a temporary and the result of delay_now. The
// second ref reads lag (13.4.1, 13.4.2, 13.5.1, 13.5.2). The switch uses
// the delay at 10.
module top;
  bit drive;
  wire src = drive, y;
  int lag = 1, stamp;
  function automatic void copy(output int dst, input int value);
    dst = value;
  endfunction
  function automatic void bump(inout int value);
    value++;
  endfunction
  function automatic void put(ref int dst, input int value, ref int limit);
    dst = value < limit ? value : limit;
  endfunction
  function automatic void forward(ref int dst, input int value);
    put(dst, value, lag);
  endfunction
  function automatic int delay_now();
    int tmp;
    copy(tmp, lag - 1);
    bump(tmp);
    forward(delay_now, tmp);
  endfunction

  nmos #(delay_now()) sw(y, src, 1'b1);
  always @(posedge y) stamp = $time;
  initial begin
    #7 lag = 3;
    #3 drive = 1;
    #10 $display("%0d", stamp);
  end
  // CHECK: 13
endmodule
