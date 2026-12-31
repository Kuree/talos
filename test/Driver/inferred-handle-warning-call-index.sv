// RUN: talos -emit-sim %s -o %t 2>&1 | FileCheck %s --implicit-check-not='warning:'

// Call arguments inside an indexed receiver are shortened in the one-line
// warning, while conditional expressions without calls keep their spelling.
interface I;
  int a, d;
  modport M(input .p({a, d}));
endinterface
class C;
  int x;
  function int read(int k); return x + k; endfunction
endclass
module m;
  I u();
  virtual I.M list[2];
  C a = new, p = a;
  C handles[2];
  int index_into_the_array, number_of_entries, oldest_entry;
  int x, z, w;
  longint y;
  function automatic int choose(input int i, n, oldest); return i; endfunction

  always @* x = handles[choose(index_into_the_array, number_of_entries, oldest_entry)].x;
  always_comb y = list[choose(index_into_the_array, number_of_entries, oldest_entry)].p;
  always_comb z = handles[choose(index_into_the_array, number_of_entries, oldest_entry)].read(index_into_the_array);
  always @* w = (index_into_the_array == 0 ? p : a).x;
endmodule
module top;
  for (genvar i = 0; i < 2; i++) begin
    m inst();
  end
endmodule

// CHECK-DAG: :23:17: warning: @* does not react to changes of 'handles[choose(...)].x'
// CHECK-DAG: :24:19: warning: always_comb does not react to changes of 'list[choose(...)].p'
// CHECK-DAG: :25:19: warning: always_comb does not react to changes of 'handles[choose(...)].read(...)'
// CHECK-DAG: :26:18: warning: @* does not react to changes of '(index_into_the_array == 0 ? p : a).x'
