// RUN: talos -O3 -emit-sim %s | FileCheck %s --check-prefix=IR
// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A static output argument written completely by a nest of plain counted for
// loops, or by a loop whose counter is passed only as an input argument, needs
// no stored copy (IEEE 1800-2023 12.7.1, 13.4.2, 13.5.1, 13.5.2). Passing the
// counter by ref, inout, or output, leaving a gap, or breaking early retains
// the earlier bits.

// IR-DAG: simulation.storage.decl {{.*}} hierarchy "top.flip_nested.b" {{.*}}simulation.unstored_variable
// IR-DAG: simulation.storage.decl {{.*}} hierarchy "top.flip_input.b" {{.*}}simulation.unstored_variable
// IR-DAG: simulation.storage.decl {{.*}} hierarchy "top.flip_ref.b" {{.*}}
// IR-NOT: hierarchy "top.flip_ref.b" {{.*}}simulation.unstored_variable
// IR-DAG: simulation.storage.decl {{.*}} hierarchy "top.flip_inout.b" {{.*}}
// IR-NOT: hierarchy "top.flip_inout.b" {{.*}}simulation.unstored_variable
// IR-DAG: simulation.storage.decl {{.*}} hierarchy "top.flip_out.b" {{.*}}
// IR-NOT: hierarchy "top.flip_out.b" {{.*}}simulation.unstored_variable

module top;
  function automatic bit inv(bit [7:0] v, int k);
    return ~v[k];
  endfunction

  function automatic void bump_ref(ref int k, input bit s);
    if (!s) k++;
  endfunction

  function automatic void bump_inout(inout int k, input bit s);
    if (!s) k++;
  endfunction

  function automatic void set_out(output int k, input int v);
    k = v;
  endfunction

  function void flip_nested(bit [3:0][3:0] a, output bit [3:0][3:0] b);
    for (int i = 0; i < 4; i++)
      for (int j = 3; j >= 0; j--)
        b[i][j] = ~a[i][j];
  endfunction

  function void flip_input(bit [7:0] a, output bit [7:0] b);
    for (int i = 0; i < 8; i++)
      b[i] = inv(a, i);
  endfunction

  function void flip_ref(bit s, output bit [7:0] b);
    for (int i = 0; i < 8; i++) begin
      bump_ref(i, s);
      b[i] = s;
    end
  endfunction

  function void flip_inout(bit s, output bit [7:0] b);
    for (int i = 0; i < 8; i++) begin
      bump_inout(i, s);
      b[i] = s;
    end
  endfunction

  function void flip_out(bit s, output bit [7:0] b);
    for (int i = 0; i < 8; i++) begin
      if (!s && i == 2) set_out(i, 3);
      b[i] = s;
    end
  endfunction

  function void flip_nested_rev(bit s, output bit [3:0][3:0] b);
    for (int i = 0; i < 4; i++)
      for (int j = 0; j < 4; j++)
        if (s || i >= 2) b[i][j] = s;
        else b[3 - i][j] = s;
  endfunction

  bit [3:0][3:0] g1, g2, r1, r2;
  bit [7:0] v1, v2, a1, a2, c1, c2, d1, d2;

  initial begin
    flip_nested(16'hb1a5, g1);
    flip_nested(g1, g2);
    flip_input(8'ha5, v1);
    flip_input(v1, v2);
    flip_ref(1, a1);
    flip_ref(0, a2);
    flip_inout(1, c1);
    flip_inout(0, c2);
    flip_out(1, d1);
    flip_out(0, d2);
    flip_nested_rev(1, r1);
    flip_nested_rev(0, r2);
    $display("%h %h / %h %h / %h %h / %h %h / %h %h / %h %h",
             g1, g2, v1, v2, a1, a2, c1, c2, d1, d2, r1, r2);
    // CHECK: 4e5a b1a5 / 5a a5 / ff 55 / ff 55 / ff 04 / ffff 00ff
  end
endmodule
