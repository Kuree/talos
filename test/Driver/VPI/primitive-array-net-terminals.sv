// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared %S/Inputs/primitive-array-net-terminals.c -I%resource_dir/include -o %t.so
// RUN: talos -O3 --vpi=full %s -sv_lib %t -o %t.exe
// RUN: %t.exe | FileCheck %s

primitive copybit(q, d);
  output q; input d;
  table 0 : 0; 1 : 1; endtable
endprimitive

module top;
  typedef struct packed {logic [1:0] hi; bit lo;} word_t;
  wire word_t n[2:1][-1:1];
  logic [1:0] data = 2'b10;
  logic enabled = 1;
  buf gates[1:0](n[1][-1].hi, data);
  bufif1 conditional_gate(n[2][1][1], data[1], enabled);
  copybit udp_cell(n[2][-1][2], data[0]);
  import "DPI-C" context function void check_terminals(input int step);
  initial begin
    #1 check_terminals(0);
    #1 $display("pending %b", n[1][-1]);
    #2 $display("deposit %b %b %b", n[1][-1], n[2][1], n[2][-1]);
    check_terminals(1);
    #1 $display("force %b %b %b", n[1][-1], n[2][1], n[2][-1]);
    enabled = 0;
    #1 check_terminals(2);
    $display("held %b", n[2][1]);
  end
endmodule
// CHECK: pending 10z
// CHECK-NEXT: deposit 11z z1z 0zz
// CHECK-NEXT: force 11z z0z 0zz
// CHECK-NEXT: held z0z
