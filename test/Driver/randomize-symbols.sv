// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0 && not --status=19 %t/o0 2> %t/errors | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: FileCheck %s --check-prefix=ERROR --implicit-check-not=error: < %t/errors
// RUN: talos --execution-tier=native -O3 %s -o %t/o3 && not --status=19 %t/o3 2> %t/errors.o3 | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: diff %t/errors %t/errors.o3
// RUN: talos --execution-tier=native -O3 --two-state %s -o %t/two && %t/two | FileCheck %s --check-prefix=CHECK --check-prefix=TWO
// RUN: talos --execution-tier=bytecode -O1 %s -o %t/bytecode && not --status=19 %t/bytecode 2> %t/errors.bytecode | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: diff %t/errors %t/errors.bytecode

// An operand of a live constraint with an x or z bit is an error, whatever the
// operators around it make of it (IEEE 1800-2023 18.3). Only a state guard
// that rules the expression out excuses it (18.5.12). A function or a
// conversion to two states takes the bits of its operand as they are. Each
// place prints one message for the whole simulation.
module top;
  typedef bit [3:0] B;
  typedef struct packed { logic [1:0] hi; bit [1:0] lo; } Packed;
  typedef struct { logic [3:0] unread, read; } Unpacked;
  typedef union packed { logic [3:0] whole; Packed parts; } Union;

  class Item;
    logic [3:0] value;
  endclass

  function automatic bit unknown(logic [3:0] value);
    return $isunknown(value);
  endfunction
  function automatic logic [3:0] same(logic [3:0] value);
    return value;
  endfunction

  logic [3:0] s;
  logic [69:0] wide;
  logic [199:0] wider;
  bit off;
  bit [3:0] x;
  bit [199:0] y;
  logic [3:0] fixed[2];
  logic [3:0] dynamic[];
  logic [3:0] queue[$];
  logic [3:0] entries[int];
  Packed parts;
  Unpacked members;
  Union either;
  Item item = new;

  string results;
  function automatic void note(int ok);
    results = {results, ok ? "1" : "0"};
  endfunction
  function automatic void print(string name);
    $display("%s %s", name, results);
    results = "";
  endfunction

  initial begin
    for (int round = 0; round < 3; round++) begin
      s = round == 0 ? 4'b1xx1 : round == 1 ? 4'b1zz1 : 4'd9;
      wide = {s, 66'd1};
      wider = {s, 196'd1};
      fixed = '{4'd9, s};
      dynamic = '{4'd9, s};
      queue = '{4'd9, s};
      entries[1] = 9;
      entries[2] = s;
      parts = s;
      members = '{s, 4'd9};
      either.whole = s;
      item.value = s;

      // Operators around the operand.
      // ERROR-COUNT-13: error: constraint state contains X or Z
      note(std::randomize() with { s != 0; });
      note(std::randomize() with { !(s == 0); });
      note(std::randomize() with { (s != 0) && !off; });
      note(std::randomize() with { off || (s != 0); });
      note(std::randomize() with { (s & 4'b1001) == 9; });
      note(std::randomize() with { (s | 4'b0110) == 15; });
      note(std::randomize() with { |s; });
      note(std::randomize() with { (s != 0) ? 1 : 0; });
      note(std::randomize() with { (s != 0) -> 1; });
      note(std::randomize() with { s < 4'd12; });
      note(std::randomize() with { {s, 1'b0} != 0; });
      note(std::randomize(x) with { x == s[2:0]; });
      note(std::randomize(x) with { if (s[1]) x == 1; else x == 2; });
      print("operators");

      // State that rules the operand out, and values that were converted.
      note(std::randomize() with { !off || (s != 0); });
      note(std::randomize() with { (off && (s != 0)) -> 0; });
      note(std::randomize(x) with { off -> x == s; });
      note(std::randomize(x) with { if (!off) x == 1; else x == s; });
      note(std::randomize(x) with { x == (off ? s : 4'd3); });
      note(std::randomize() with { B'(s) != 0; });
      note(std::randomize(x) with { x == B'(s & 4'b1001); });
      note(std::randomize(x) with { x == s[3]; });
      note(std::randomize(x) with { x == unknown(s); });
      note(std::randomize(x) with { x == members.read; });
      note(std::randomize(x) with { x == parts.lo; });
      note(std::randomize(x) with { x == fixed[0]; x == queue[0]; x == entries[1]; });
      print("excused");

      // Every kind of value.
      // ERROR-COUNT-12: error: constraint state contains X or Z
      note(std::randomize(y) with { y == wide; });
      note(std::randomize(y) with { y == wider; });
      note(std::randomize(y) with { y[69:66] == wide[69:66]; });
      note(std::randomize(x) with { x == fixed[1]; });
      note(std::randomize(x) with { x == dynamic[1]; });
      note(std::randomize(x) with { x == queue[$]; });
      note(std::randomize(x) with { x == entries[2]; });
      note(std::randomize(x) with { x == parts.hi; });
      note(std::randomize(x) with { x == members.unread; });
      note(std::randomize(x) with { x == either.whole; });
      note(std::randomize(x) with { x == item.value; });
      note(std::randomize(x) with { x == same(s); });
      print("values");

      // A set, also where another member matches.
      // ERROR-COUNT-10: error: constraint state contains X or Z
      note(std::randomize(x) with { x inside {s, 9}; });
      note(std::randomize(x) with { !(x inside {s}); });
      note(std::randomize(x) with { x inside {[s:15], 9}; });
      note(std::randomize(x) with { x inside {fixed}; });
      note(std::randomize(x) with { x inside {dynamic}; });
      note(std::randomize(x) with { x inside {queue}; });
      note(std::randomize(x) with { x inside {entries}; });
      note(std::randomize(x) with { x + 4'd1 inside {queue}; });
      note(std::randomize() with { 4'd9 inside {s, 9}; });
      note(std::randomize(x) with { foreach (queue[i]) x != queue[i]; });
      print("sets");
    end
    // A failed call keeps the value (18.6.3).
    s = 4'bx;
    x = 7;
    // ERROR: error: constraint state contains X or Z
    note(std::randomize(x) with { x == s; });
    print($sformatf("kept %0d", x));
  end
endmodule
// FOUR: operators 0000000000000
// TWO: operators 1111111111111
// CHECK-NEXT: excused 111111111111
// FOUR-NEXT: values 000000000000
// TWO-NEXT: values 111111111111
// FOUR-NEXT: sets 0000000000
// TWO-NEXT: sets 1111111111
// FOUR-NEXT: operators 0000000000000
// TWO-NEXT: operators 1111111111111
// CHECK-NEXT: excused 111111111111
// FOUR-NEXT: values 000000000000
// TWO-NEXT: values 111111111111
// FOUR-NEXT: sets 0000000000
// TWO-NEXT: sets 1111111111
// CHECK-NEXT: operators 1111111111111
// CHECK-NEXT: excused 111111111111
// CHECK-NEXT: values 111111111111
// CHECK-NEXT: sets 1111111111
// FOUR-NEXT: kept 7 0
// TWO-NEXT: kept 0 1
