// RUN: rm -rf %t && mkdir -p %t
// RUN: talos -O0 %s -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 %s -o %t/o3 && %t/o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t/two && %t/two | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t/gen && %t/gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t/bc && %t/bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t/chk && %t/chk | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 9.2.2.3, 10.4.2, 13.4.4: an always_comb or
// always_latch does not retrigger itself through its own nonblocking, delayed,
// virtual-method, or forked writes, while external writers (including an
// always_ff calling a shared helper) still wake it.

module top;
  bit [1:0] b, l, d, e, f, s;
  bit v, y, tick, clk, ext_val, en;
  int sel, rb, rl, rd, re, rf, rs, rv;

  class Base;
    virtual function void toggle(); endfunction
  endclass
  class Derived extends Base;
    virtual function void toggle(); v <= ~v; endfunction
  endclass
  Derived drv = new;
  Base base = drv;

  function automatic void write_shared(int i, bit val);
    s[i] <= val;
  endfunction
  task automatic ff_write_shared(bit val);
    write_shared(0, val);
  endtask
  function automatic void fork_write(int i);
    fork
      fork
        #1 f[i] = ~f[0];
      join_none
    join_none
  endfunction
  task automatic clear_ext();
    d[0] = 0;
    e[0] = 0;
    f[0] = 0;
  endtask

  always_comb begin
    rb++;
    if (rb > 9) begin $display("runaway_b"); $finish; end
    b[sel] <= ~b[0];
  end
  always_latch begin
    rl++;
    if (rl > 9) begin $display("runaway_l"); $finish; end
    if (en) l[sel] <= ~l[0];
  end
  always_comb begin
    rv++;
    if (rv > 9) begin $display("runaway_v"); $finish; end
    y = v ^ tick;
    base.toggle();
  end
  always_comb begin
    rd++;
    if (rd > 9) begin $display("runaway_d"); $finish; end
    d[sel] <= #1 ~d[0];
  end
  always_comb begin
    re++;
    if (re > 9) begin $display("runaway_e"); $finish; end
    e[sel] <= @(posedge clk) ~e[0];
  end
  always_comb begin
    rf++;
    if (rf > 9) begin $display("runaway_f"); $finish; end
    fork_write(sel);
  end
  always_comb begin
    rs++;
    if (rs > 9) begin $display("runaway_s"); $finish; end
    write_shared(sel, ~s[0]);
  end
  always_ff @(posedge clk) ff_write_shared(ext_val);

  initial begin
    en = 1;
    #2 $display("t2 %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d",
                b, rb, l, rl, v, rv, d, rd, e, re, f, rf, s, rs);
    clk = 1; #1 clk = 0;
    #1 $display("t4 %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d",
                b, rb, l, rl, v, rv, d, rd, e, re, f, rf, s, rs);
    sel = 1; tick = 1;
    #2 $display("t6 %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d",
                b, rb, l, rl, v, rv, d, rd, e, re, f, rf, s, rs);
    clear_ext();
    ext_val = 0;
    #1 clk = 1; #1 clk = 0;
    #2 $display("t10 %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d %b/%0d",
                b, rb, l, rl, v, rv, d, rd, e, re, f, rf, s, rs);
  end
endmodule

// CHECK: t2 01/1 01/1 1/1 01/1 00/1 01/1 01/1
// CHECK-NEXT: t4 01/1 01/1 1/1 01/1 01/1 01/1 01/2
// CHECK-NEXT: t6 01/2 01/2 0/2 01/2 01/2 01/2 01/3
// CHECK-NEXT: t10 01/2 01/2 0/2 10/3 10/3 10/3 10/4
