// RUN: talos --two-state %s -o %t 2>&1 | FileCheck %s --implicit-check-not=warning:
// RUN: %t | FileCheck %s --check-prefix=VAL
// RUN: talos -O3 --two-state --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s --check-prefix=VAL
// RUN: talos %s -o %t.4s 2>&1 | FileCheck %s --check-prefix=NONE --allow-empty

// NONE-NOT: warning:

// Every untracked z source driving a pulled / wired-and / mixed-strength net
// produces exactly one plain-English warning; a clean no-z design produces
// zero warnings.

module top;
  bit e = 0;
  logic [3:0] d = 4'b0101;
  logic [1:0] idx = 0;

  // 1. Function that may return z -> tri1 (1 warning).
  function automatic logic [3:0] zfn(bit en, logic [3:0] x);
    return en ? x : 'z;
  endfunction
  tri1 [3:0] t_fn;
  // CHECK: two-state-pulled-warnings.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from function 'zfn' drives this pulled net to 0
  assign t_fn = zfn(e, d);

  // 2. bufif1 -> wire -> tri1 with no z literal on that path (1 warning).
  wire w_buf;
  bufif1 (w_buf, 1'b0, e);
  tri1 t_buf;
  // CHECK: two-state-pulled-warnings.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from 'top.w_buf' drives this pulled net to 0
  assign t_buf = w_buf;

  // 3. highz0 strength -> wire -> tri1 (1 warning).
  wire w_hz;
  assign (highz0, strong1) w_hz = e;
  tri1 t_hz;
  // CHECK: two-state-pulled-warnings.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from 'top.w_hz' drives this pulled net to 0
  assign t_hz = w_hz;

  // 4. Streaming concatenation with z -> tri1 (no crash, 1 warning).
  tri1 [3:0] t_stream;
  // CHECK: two-state-pulled-warnings.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from this expression drives this pulled net to 0
  assign t_stream = {>>{e ? d : 4'bz}};

  // 5. Dynamic shift of z expression -> tri1 (1 warning).
  tri1 [3:0] t_dyn;
  // CHECK: two-state-pulled-warnings.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from this expression drives this pulled net to 0
  assign t_dyn = (e ? d : 4'bz) << idx;

  // 6. Switch-connected net -> tri1 (1 warning).
  wire w_sw_a, w_sw_b;
  assign w_sw_a = e ? 1'b0 : 1'bz;
  tran (w_sw_a, w_sw_b);
  tri1 t_sw;
  // CHECK: two-state-pulled-warnings.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from 'top.w_sw_b' drives this pulled net to 0
  assign t_sw = w_sw_b;

  // 7. Forced net with z -> tri1 (1 warning).
  wire w_frc;
  assign w_frc = 1'b0;
  tri1 t_frc;
  // CHECK: two-state-pulled-warnings.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from 'top.w_frc' drives this pulled net to 0
  assign t_frc = w_frc;

  // 8. Unpacked array element with z -> tri1 (1 warning).
  logic [3:0] arr [0:1];
  always_comb arr[0] = e ? d : 'z;
  tri1 [3:0] t_arr;
  // CHECK: two-state-pulled-warnings.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from 'top.arr' drives this pulled net to 0
  assign t_arr = arr[0];

  // 9. Partially undriven wire -> tri1 (1 warning).
  wire [3:0] w_part;
  assign w_part[1:0] = 2'b10;
  tri1 [3:0] t_part;
  // CHECK: two-state-pulled-warnings.sv":[[#@LINE+1]]:{{[0-9]+}}): warning: with --two-state, a z from 'top.w_part' drives this pulled net to 0
  assign t_part = w_part;

  // Clean no-z paths to tri1 / wand / mixed-strength: ZERO warnings!
  function automatic logic [3:0] clean_fn(logic [3:0] x);
    return ~x;
  endfunction
  wire [3:0] w_clean = d;
  tri1 [3:0] t_clean1 = d;
  tri1 [3:0] t_clean2 = clean_fn(d);
  tri1 [3:0] t_clean3 = w_clean;
  tri1 [1:0] t_clean_slice = w_part[1:0];

  initial begin
    force w_frc = 1'bz;
    #1 $display("v %h %b %b %h %h %b %b %h %h clean=%h,%h,%h,%b",
                t_fn, t_buf, t_hz, t_stream, t_dyn, t_sw, t_frc, t_arr, t_part,
                t_clean1, t_clean2, t_clean3, t_clean_slice);
    // VAL: v 0 0 0 0 0 0 0 0 2 clean=5,a,5,10
    release w_frc;
    $finish;
  end
endmodule
