// RUN: talos -O0 %s -o %t && %t | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 %s -o %t && %t | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s --check-prefix=FOUR

// A union member of a 2-state type shares bits that can hold X and Z. It reads
// them as 0, but a write to a part of it leaves the other bits as they were,
// also where the part goes beyond the end of the member, or where a ref
// argument names it (IEEE 1800-2023 6.11.2, 7.3, 11.5.1, 13.5.2).
// FOUR: part zzzzzzzz11zzzzzz
// TWO: part 0000000011000000
// FOUR-NEXT: copy zzzzzz01zzzzzzzz
// TWO-NEXT: copy 0000000100000000
// FOUR-NEXT: ref zzzzzzzz1zzz101z
// TWO-NEXT: ref 0000000010001010
// FOUR-NEXT: slice a5zz
// TWO-NEXT: slice a500
// FOUR-NEXT: queue zzzzzzzzzzzz101z
// TWO-NEXT: queue 0000000000001010
// FOUR-NEXT: class zzzzzzzzzzzz101z
// TWO-NEXT: class 0000000000001010
typedef bit [7:0] words[2];
typedef union { logic [15:0] all; bit [15:0] bits; bit [1:0][7:0] pair; words bytes; } tuple_t;
module top;
  class C;
    tuple_t t;
  endclass
  tuple_t v, q[$];
  C c = new;
  int k = 6;
  function automatic void set(output bit [2:0] o);
    o = 3;
  endfunction
  function automatic void put(ref bit [15:0] b);
    b[3:1] = 5;
    b[7] += 1;
  endfunction
  function automatic void put_byte(ref words w);
    w[1+:1] = '{8'ha5};
  endfunction
  function automatic void put_union(ref tuple_t u);
    u.bits[3:1] = 5;
  endfunction
  initial begin
    v.all = 'z;
    v.pair[0][k+:4] = '1;
    $display("part %b", v.all);
    v.all = 'z;
    set(v.pair[1][k-7+:3]);
    $display("copy %b", v.all);
    v.all = 'z;
    put(v.bits);
    $display("ref %b", v.all);
    v.all = 'z;
    put_byte(v.bytes);
    $display("slice %h", v.all);
    v.all = 'z;
    q.push_back(v);
    put_union(q[0]);
    $display("queue %b", q[0].all);
    c.t.all = 'z;
    put_union(c.t);
    $display("class %b", c.t.all);
  end
endmodule
