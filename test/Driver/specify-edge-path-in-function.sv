// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 30.4.3, 30.5.3: edge-sensitive specify paths apply across
// function, task, ref, output, class-method, initial, and nested-wait writers,
// choosing the latest active source transition and shortest delay on ties.
// CHECK: t7 0 0 0 0 0 0
// CHECK-NEXT: t8 0
// CHECK-NEXT: t10 1 1 1 1 1 1
// CHECK-NEXT: t13 0
// CHECK-NEXT: multi sim=8 later=9 clsrst=11/0 nstrst=11/0 ref=11 out=11 init=11 cls=11 slice=11

module m_listdelay(input wire c, d, r, output logic y = 0);
  function automatic void put(input logic a); y = a; endfunction
  always @(posedge c or posedge r) #1 put(d);
  specify (posedge c => (y +: d)) = 4; endspecify
endmodule

module m_abort(input wire c, d, r, en, output logic y = 0);
  function automatic void put(input logic a); y = a; endfunction
  always @(posedge c) #2 put(d);
  always @(posedge r) if (en) put(0);
  specify (posedge c => (y +: d)) = 4; endspecify
endmodule

module m_sameedge(input wire c, d, en, output logic y = 0);
  function automatic void put(input logic a); y = a; endfunction
  always @(posedge c) if (!en) #1 put(d);
  always @(posedge c) if (en) put(0);
  specify (posedge c => (y +: d)) = 4; endspecify
endmodule

module m_cond_derived(input wire c, d, en, output logic y = 0);
  function automatic void put(input logic a); y = a; endfunction
  always @(posedge (c && d)) #1 put(d);
  specify if (!en) (posedge c => (y +: d)) = 4; endspecify
endmodule

module m_rec_task(input wire c, d, output logic y = 0);
  function automatic void put_rec(input int n, input logic a);
    if (n > 0) put_rec(n - 1, a);
    else y = a;
  endfunction
  task automatic run();
    #1 put_rec(3, d);
  endtask
  always @(posedge c) run();
  specify (posedge c => (y +: d)) = 4; endspecify
endmodule

module m_resetwait(input wire c, d, r, output logic y = 0);
  function automatic void put(input logic a); y = a; endfunction
  always @(posedge c) y = d;
  always @(posedge r) begin
    @(negedge r);
    put(0);
  end
  specify (posedge c => (y +: d)) = 4; endspecify
endmodule

module m_sim(input wire c, r, d, g, output logic y = 0);
  function automatic void put(input logic v); y = v; endfunction
  always @(posedge c) #0 put(d);
  always @(posedge r) if (g) put(0);
  specify
    (posedge c => (y : d)) = 6;
    (posedge r => (y : d)) = 3;
  endspecify
endmodule

module m_later(input wire c, r, d, g, output logic y = 0);
  function automatic void put(input logic v); y = v; endfunction
  always @(posedge c) #2 put(d);
  always @(posedge r) if (g) put(0);
  specify
    (posedge c => (y : d)) = 6;
    (posedge r => (y : d)) = 3;
  endspecify
endmodule

module m_class_reset(input wire c, r, d, output logic y = 0);
  class C; function void clear(); y = 0; endfunction endclass
  C h = new;
  always @(posedge c) y = d;
  always @(posedge r) h.clear();
  specify (posedge c => (y : d)) = 6; endspecify
endmodule

module m_nested_reset(input wire c, r, d, output logic y = 0);
  function automatic void put(input logic v); y = v; endfunction
  always @(posedge c) y = d;
  always @(posedge c) begin @(posedge r); put(0); end
  specify (posedge c => (y : d)) = 6; endspecify
endmodule

module m_ref_alias(input wire c, d, g, output logic y = 0);
  function automatic void put(ref logic q, input logic v); q = v; endfunction
  always @(posedge c) if (g) y = d; else put(y, d);
  specify (posedge c => (y : d)) = 6; endspecify
endmodule

module m_output_arg(input wire c, d, output logic y = 0);
  function automatic void put(output logic q, input logic v); q = v; endfunction
  always @(posedge c) put(y, d);
  specify (posedge c => (y : d)) = 6; endspecify
endmodule

module m_init_writer(input wire c, d, g, output logic y = 0);
  function automatic void put(input logic v); y = v; endfunction
  always @(posedge c) if (g) y = d;
  initial begin @(posedge c); put(d); end
  specify (posedge c => (y : d)) = 6; endspecify
endmodule

module m_class_writer(input wire c, d, output logic y = 0);
  class C; function void put(logic v); y = v; endfunction endclass
  C h = new;
  always @(posedge c) h.put(d);
  specify (posedge c => (y : d)) = 6; endspecify
endmodule

module m_src_slice(input wire [1:0] c, input wire d, output logic y = 0);
  function automatic void put(input logic v); y = v; endfunction
  always @(posedge c[1]) put(d);
  specify (posedge c[1] => (y : d)) = 6; endspecify
endmodule

module top;
  bit c, r, r1, r2, en;
  bit d = 1;
  wire y1, y2, y3, y4, y5, y6;
  m_listdelay u1(c, d, r1, y1);
  m_abort u2(c, d, r, en, y2);
  m_sameedge u3(c, d, en, y3);
  m_cond_derived u4(c, d, en, y4);
  m_rec_task u5(c, d, y5);
  m_resetwait u6(c, d, r2, y6);

  bit mc = 0, mr_sim = 0, mr_later = 0, mr_rst = 0;
  bit [1:0] mvec = 0;
  wire ys, yl, ycr, ynr, yref, yout, yinit, ycls, ysl;
  int ts = -1, tl = -1, tcr = -1, tnr = -1, tref = -1, tout = -1, tinit = -1,
      tcls = -1, tsl = -1;
  m_sim us(mc, mr_sim, d, 1'b0, ys);
  m_later ul(mc, mr_later, d, 1'b0, yl);
  m_class_reset ucr(mc, mr_rst, d, ycr);
  m_nested_reset unr(mc, mr_rst, d, ynr);
  m_ref_alias uref(mc, d, 1'b0, yref);
  m_output_arg uout(mc, d, yout);
  m_init_writer uinit(mc, d, 1'b0, yinit);
  m_class_writer ucls(mc, d, ycls);
  m_src_slice usl(mvec, d, ysl);

  always @(posedge ys) ts = $time;
  always @(posedge yl) tl = $time;
  always @(posedge ycr) tcr = $time;
  always @(posedge ynr) tnr = $time;
  always @(posedge yref) tref = $time;
  always @(posedge yout) tout = $time;
  always @(posedge yinit) tinit = $time;
  always @(posedge ycls) tcls = $time;
  always @(posedge ysl) tsl = $time;

  initial begin
    #5 c = 1; mc = 1; mr_sim = 1; mvec = 2'b10;
    #1 r = 1; mr_later = 1;
    #1 $display("t7 %b %b %b %b %b %b", y1, y2, y3, y4, y5, y6);
    #1 $display("t8 %b", y2);
    #2 $display("t10 %b %b %b %b %b %b", y1, y2, y3, y4, y5, y6);
    #1 r2 = 1;
    #1 r2 = 0;
    #1 $display("t13 %b", y6);
    #2 mr_rst = 1;
    #2 $display("multi sim=%0d later=%0d clsrst=%0d/%b nstrst=%0d/%b ref=%0d out=%0d init=%0d cls=%0d slice=%0d",
                ts, tl, tcr, ycr, tnr, ynr, tref, tout, tinit, tcls, tsl);
    $finish(0);
  end
endmodule
