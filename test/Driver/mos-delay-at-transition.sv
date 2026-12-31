// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The MOS controls stay on. The data changes at time 9 when both
// functions give 3. Changing the delay again at 10 does not move the
// pending transition (28.7, 28.9, 28.16). The pass switch delays its
// control instead (28.8).
// CHECK: 12 12 12 12 12 12 12 12
module top;
  bit request, on = 1;
  int lag = 1;
  function automatic int setting();
    return lag;
  endfunction
  function automatic int delay_now();
    return setting();
  endfunction
  function automatic int timed();
    return $time >= 4 ? 3 : 1;
  endfunction
  wire source = request;
  wire high = 1;
  wire [6:0] y;
  wire #(delay_now()) delayed;
  assign delayed = source;
  nmos #(lag) a(y[0], source, on);
  nmos #(delay_now()) b(y[1], source, on);
  rpmos #(timed()) c(y[2], source, !on);
  cmos #(delay_now(), 2, 5) d(y[3], source, on, !on);
  rcmos #(timed()) e(y[4], source, on, !on);
  buf #(delay_now()) f(y[5], source);
  tranif1 #(delay_now()) g(y[6], high, request);
  int stamps[8];
  for (genvar i = 0; i < 7; i++)
    always @(posedge y[i]) stamps[i] = $time;
  always @(posedge delayed) stamps[7] = $time;
  initial begin
    #4 lag = 3;
    #5 request = 1;
    #1 lag = 7;
    #8 $display("%0d %0d %0d %0d %0d %0d %0d %0d", stamps[0], stamps[1],
                 stamps[2], stamps[3], stamps[4], stamps[5], stamps[6], stamps[7]);
    $finish(0);
  end
endmodule
