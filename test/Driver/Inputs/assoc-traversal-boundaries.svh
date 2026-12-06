// IEEE 1800-2023 7.9.6–7.9.7 (LRM lines 10412–10415 and 10445–10447):
// next and prev select the strict successor and predecessor. A miss keeps
// the original index. The five probes cover both endpoints and all gaps.
`define TEST_BOUNDARIES(NAME, KEY, FORMAT) \
  task automatic check_``NAME(input KEY probes[5]); \
    int entries[KEY]; \
    entries[probes[1]] = 1; \
    entries[probes[3]] = 3; \
    foreach (probes[i]) begin \
      KEY next_key = probes[i]; \
      KEY prev_key = probes[i]; \
      int next_status = entries.next(next_key); \
      int prev_status = entries.prev(prev_key); \
      $display("%s %0d next=%0d:%s prev=%0d:%s", `"NAME`", i, \
               next_status, $sformatf(FORMAT, next_key), \
               prev_status, $sformatf(FORMAT, prev_key)); \
    end \
  endtask

module top;
  typedef int signed signed_key;
  typedef longint unsigned unsigned_key;
  typedef bit [128:0] wide_key;

  `TEST_BOUNDARIES(signed, signed_key, "%0d")
  `TEST_BOUNDARIES(unsigned, unsigned_key, "%0h")
  `TEST_BOUNDARIES(string, string, "%s")
  `TEST_BOUNDARIES(wide, wide_key, "%0h")

  initial begin
    check_signed('{-99, -5, 0, 9, 99});
    check_unsigned('{64'h0, 64'h7ffffffffffffffe,
                     64'h8000000000000000, 64'hfffffffffffffffe,
                     64'hffffffffffffffff});
    check_string('{"a", "c", "d", "f", "z"});
    check_wide('{129'h0, 129'h0ffffffffffffffffffffffffffffffff,
                 129'h100000000000000000000000000000001,
                 129'h100000000000000010000000000000003,
                 129'h1ffffffffffffffffffffffffffffffff});
    $finish;
  end
endmodule

`undef TEST_BOUNDARIES

// CHECK: signed 0 next=1:-5 prev=0:-99
// CHECK-NEXT: signed 1 next=1:9 prev=0:-5
// CHECK-NEXT: signed 2 next=1:9 prev=1:-5
// CHECK-NEXT: signed 3 next=0:9 prev=1:-5
// CHECK-NEXT: signed 4 next=0:99 prev=1:9
// CHECK-NEXT: unsigned 0 next=1:7ffffffffffffffe prev=0:0
// CHECK-NEXT: unsigned 1 next=1:fffffffffffffffe prev=0:7ffffffffffffffe
// CHECK-NEXT: unsigned 2 next=1:fffffffffffffffe prev=1:7ffffffffffffffe
// CHECK-NEXT: unsigned 3 next=0:fffffffffffffffe prev=1:7ffffffffffffffe
// CHECK-NEXT: unsigned 4 next=0:ffffffffffffffff prev=1:fffffffffffffffe
// CHECK-NEXT: string 0 next=1:c prev=0:a
// CHECK-NEXT: string 1 next=1:f prev=0:c
// CHECK-NEXT: string 2 next=1:f prev=1:c
// CHECK-NEXT: string 3 next=0:f prev=1:c
// CHECK-NEXT: string 4 next=0:z prev=1:f
// CHECK-NEXT: wide 0 next=1:ffffffffffffffffffffffffffffffff prev=0:0
// CHECK-NEXT: wide 1 next=1:100000000000000010000000000000003 prev=0:ffffffffffffffffffffffffffffffff
// CHECK-NEXT: wide 2 next=1:100000000000000010000000000000003 prev=1:ffffffffffffffffffffffffffffffff
// CHECK-NEXT: wide 3 next=0:100000000000000010000000000000003 prev=1:ffffffffffffffffffffffffffffffff
// CHECK-NEXT: wide 4 next=0:1ffffffffffffffffffffffffffffffff prev=1:100000000000000010000000000000003
