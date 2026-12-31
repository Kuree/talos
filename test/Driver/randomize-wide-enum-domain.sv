// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 18.3: randomize() gives a variable of an enum type one of the
// values of that type, however wide the type is and whether or not another
// constraint names the variable.

module top;
  typedef enum bit [64:0] {A1 = 1, A2 = 65'h1_0000_0000_0000_0002} bit_e;
  typedef enum logic [129:0] {B1 = 1, B2 = {2'b10, 128'd2}} logic_e;
  typedef enum bit [2:0] {S1 = 1, S2 = 2} small_e;
  typedef struct { rand bit_e e; rand int n; } pair_t;

  class Bits; rand bit_e e; bit [64:0] want; constraint c { 65'(e) == want; } endclass
  class Logic; rand logic_e e; bit [129:0] want; constraint c { 130'(e) == want; } endclass
  class Array; rand logic_e a[2]; bit [129:0] want; constraint c { 130'(a[1]) == want; } endclass
  class Small; rand small_e a[30]; bit [2:0] want; constraint c { 3'(a[7]) == want; } endclass
  class Struct; rand pair_t p; bit [64:0] want; constraint c { 65'(p.e) == want; p.n == 4; } endclass
  class Free; rand bit_e a; rand logic_e b; rand pair_t p; rand small_e s[30]; endclass
  class Same; rand bit_e a, b; constraint c { a == b; } endclass
  class Soft; rand bit_e e; constraint c { soft 65'(e) == 5; } endclass
  class Range; rand logic_e e; constraint c { 130'(e) > 7; } endclass

  Bits bits = new; Logic logics = new; Array array = new; Small narrow = new;
  Struct structure = new; Free free = new; Same same = new; Soft soft_one = new;
  Range range = new;
  int wrong;
  bit [3:0] seen;

  initial begin
    // No value of the types is 5.
    bits.want = 5; logics.want = 5; array.want = 5; narrow.want = 5; structure.want = 5;
    // CHECK: none 0 0 0 0 0
    $display("none %0d %0d %0d %0d %0d", bits.randomize(), logics.randomize(),
             array.randomize(), narrow.randomize(), structure.randomize());
    bits.want = A2; logics.want = B2; array.want = B2; narrow.want = S2; structure.want = A2;
    // CHECK: found 1 1 1 1 1
    $display("found %0d %0d %0d %0d %0d", bits.randomize(), logics.randomize(),
             array.randomize(), narrow.randomize(), structure.randomize());
    // CHECK: values 1 1 1 1 1 4
    $display("values %b %b %b %b %b %0d", bits.e == A2, logics.e == B2,
             array.a[1] == B2, narrow.a[7] == S2, structure.p.e == A2, structure.p.n);
    repeat (40) begin
      wrong += !free.randomize() || !(free.a inside {A1, A2}) ||
               !(free.b inside {B1, B2}) || !(free.p.e inside {A1, A2});
      foreach (free.s[i]) wrong += !(free.s[i] inside {S1, S2});
      seen |= {free.a == A1, free.a == A2, free.b == B1, free.b == B2};
      wrong += !same.randomize() || same.a != same.b || !(same.a inside {A1, A2});
      wrong += !soft_one.randomize() || !(soft_one.e inside {A1, A2});
      wrong += !range.randomize() || range.e != B2;
    end
    // CHECK: wrong 0 seen 1111
    $display("wrong %0d seen %b", wrong, seen);
  end
endmodule
