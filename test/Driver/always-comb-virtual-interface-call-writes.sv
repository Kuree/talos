// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// What a function that an always_comb calls writes is no input of the process,
// also where the function is called through a virtual interface (IEEE 1800-2023
// 9.2.2.2.1 b), 25.9). A member of an instance that the call does not select
// stays one.
interface sole;
  int m, n;
  function automatic void inc();
    if (m < 1000)
      m = m + 1;
  endfunction
  function automatic void later();
    if (n < 1000)
      n <= n + 1;
  endfunction
endinterface

interface pair #(int id = 0);
  int m;
  int p[4];
  function automatic void inc();
    if (m < 1000)
      m = m + 1;
  endfunction
  function automatic void set(int i, int v);
    p[i] = v;
  endfunction
endinterface

module top;
  sole s();
  pair #(1) a0(), a1();
  pair b0(), b1();
  virtual sole vs = s;
  virtual pair #(1) va = a0;
  virtual pair vb = b0, w = b0;
  int x, count[5], y[5];

  always_comb begin y[0] = vs.m * 10 + x; vs.inc(); count[0]++; end
  always_comb begin y[1] = vs.n * 10 + x; vs.later(); count[1]++; end
  // The handle selects a0 and b0; a1 and b1 stay inputs.
  always_comb begin y[2] = va.m * 10 + x; va.inc(); count[2]++; end
  always_comb begin y[3] = b1.m * 10 + x; vb.inc(); count[3]++; end
  always_comb begin y[4] = vb.p[1] * 10 + x; vb.set(2, vb.p[1]); count[4]++; end

  initial begin
    // CHECK: 0 0 0 0 0 / 1 1 1 1 1
    #1 show();
    x = 1;
    // CHECK: 11 11 11 1 1 / 2 2 2 2 2
    #1 show();
    w = b1;
    w.m = 50;
    // CHECK: 501 / 3
    #1 $display("%0d / %0d", y[3], count[3]);
    w = b0;
    w.p[1] = 7;
    // CHECK: 71 7 / 3
    #1 $display("%0d %0d / %0d", y[4], b0.p[2], count[4]);
    $finish(0);
  end

  function void show();
    $display("%0d %0d %0d %0d %0d / %0d %0d %0d %0d %0d", y[0], y[1], y[2],
             y[3], y[4], count[0], count[1], count[2], count[3], count[4]);
  endfunction
endmodule
