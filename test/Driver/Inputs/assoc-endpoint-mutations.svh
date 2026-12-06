// IEEE 1800-2023 7.9.4–7.9.5 (LRM lines 10380–10381 and 10396–10397)
// returns the extrema of the current array, including after mutations,
// rehashes and value copies. Empty arrays keep both output indices.
`define SHOW_ENDS(NAME, KEY, FORMAT, ARRAY, PHASE, SEED) \
  begin \
    KEY first_key = SEED; \
    KEY last_key = SEED; \
    int first_status = ARRAY.first(first_key); \
    int last_status = ARRAY.last(last_key); \
    $display("%s %s first=%0d:%s last=%0d:%s", `"NAME`", PHASE, \
             first_status, $sformatf(FORMAT, first_key), \
             last_status, $sformatf(FORMAT, last_key)); \
  end

`define TEST_MUTATIONS(NAME, KEY, FORMAT, KEY_AT) \
  task automatic check_``NAME; \
    int a[KEY]; \
    int b[KEY]; \
    int empty[KEY]; \
    KEY seed = KEY_AT(122); \
    a[KEY_AT(30)] = 30; \
    a[KEY_AT(20)] = 20; \
    a[KEY_AT(10)] = 10; \
    `SHOW_ENDS(NAME, KEY, FORMAT, a, "initial", seed) \
    for (int i = 9; i > 0; --i) a[KEY_AT(i)] = i; \
    for (int i = 31; i <= 120; ++i) a[KEY_AT(i)] = i; \
    `SHOW_ENDS(NAME, KEY, FORMAT, a, "grown", seed) \
    a.delete(KEY_AT(1)); \
    `SHOW_ENDS(NAME, KEY, FORMAT, a, "delete-min", seed) \
    a[KEY_AT(0)] = 0; \
    `SHOW_ENDS(NAME, KEY, FORMAT, a, "lower-insert", seed) \
    a.delete(KEY_AT(120)); \
    `SHOW_ENDS(NAME, KEY, FORMAT, a, "delete-max", seed) \
    a.delete(KEY_AT(55)); \
    `SHOW_ENDS(NAME, KEY, FORMAT, a, "delete-middle", seed) \
    b = a; \
    `SHOW_ENDS(NAME, KEY, FORMAT, b, "copy", seed) \
    a.delete(KEY_AT(0)); \
    `SHOW_ENDS(NAME, KEY, FORMAT, a, "original-change", seed) \
    b[KEY_AT(121)] = 121; \
    `SHOW_ENDS(NAME, KEY, FORMAT, b, "copy-change", seed) \
    `SHOW_ENDS(NAME, KEY, FORMAT, a, "original", seed) \
    for (int i = 0; i <= 121; ++i) a.delete(KEY_AT(i)); \
    `SHOW_ENDS(NAME, KEY, FORMAT, a, "all-erased", seed) \
    a[KEY_AT(50)] = 50; \
    `SHOW_ENDS(NAME, KEY, FORMAT, a, "erased-refill", seed) \
    b.delete(); \
    `SHOW_ENDS(NAME, KEY, FORMAT, b, "cleared", seed) \
    b[KEY_AT(21)] = 21; \
    `SHOW_ENDS(NAME, KEY, FORMAT, b, "cleared-refill", seed) \
    b = empty; \
    `SHOW_ENDS(NAME, KEY, FORMAT, b, "assigned-empty", seed) \
  endtask

module top;
  typedef int signed signed_key;
  typedef longint unsigned unsigned_key;
  typedef bit [128:0] wide_key;

  function automatic signed_key signed_at(int index);
    return index - 64;
  endfunction
  function automatic unsigned_key unsigned_at(int index);
    return 64'h8000000000000000 + unsigned_key'(index);
  endfunction
  function automatic string string_at(int index);
    return $sformatf("key%0h%0h", index >> 4, index & 15);
  endfunction
  function automatic wide_key wide_at(int index);
    return 129'h100000000000000010000000000000000 + wide_key'(index);
  endfunction

  `TEST_MUTATIONS(signed, signed_key, "%0d", signed_at)
  `TEST_MUTATIONS(unsigned, unsigned_key, "%0h", unsigned_at)
  `TEST_MUTATIONS(string, string, "%s", string_at)
  `TEST_MUTATIONS(wide, wide_key, "%0h", wide_at)

  initial begin
    check_signed();
    check_unsigned();
    check_string();
    check_wide();
    $finish;
  end
endmodule

`undef TEST_MUTATIONS
`undef SHOW_ENDS

// CHECK: signed initial first=1:-54 last=1:-34
// CHECK-NEXT: signed grown first=1:-63 last=1:56
// CHECK-NEXT: signed delete-min first=1:-62 last=1:56
// CHECK-NEXT: signed lower-insert first=1:-64 last=1:56
// CHECK-NEXT: signed delete-max first=1:-64 last=1:55
// CHECK-NEXT: signed delete-middle first=1:-64 last=1:55
// CHECK-NEXT: signed copy first=1:-64 last=1:55
// CHECK-NEXT: signed original-change first=1:-62 last=1:55
// CHECK-NEXT: signed copy-change first=1:-64 last=1:57
// CHECK-NEXT: signed original first=1:-62 last=1:55
// CHECK-NEXT: signed all-erased first=0:58 last=0:58
// CHECK-NEXT: signed erased-refill first=1:-14 last=1:-14
// CHECK-NEXT: signed cleared first=0:58 last=0:58
// CHECK-NEXT: signed cleared-refill first=1:-43 last=1:-43
// CHECK-NEXT: signed assigned-empty first=0:58 last=0:58

// CHECK: unsigned initial first=1:800000000000000a last=1:800000000000001e
// CHECK-NEXT: unsigned grown first=1:8000000000000001 last=1:8000000000000078
// CHECK-NEXT: unsigned delete-min first=1:8000000000000002 last=1:8000000000000078
// CHECK-NEXT: unsigned lower-insert first=1:8000000000000000 last=1:8000000000000078
// CHECK-NEXT: unsigned delete-max first=1:8000000000000000 last=1:8000000000000077
// CHECK-NEXT: unsigned delete-middle first=1:8000000000000000 last=1:8000000000000077
// CHECK-NEXT: unsigned copy first=1:8000000000000000 last=1:8000000000000077
// CHECK-NEXT: unsigned original-change first=1:8000000000000002 last=1:8000000000000077
// CHECK-NEXT: unsigned copy-change first=1:8000000000000000 last=1:8000000000000079
// CHECK-NEXT: unsigned original first=1:8000000000000002 last=1:8000000000000077
// CHECK-NEXT: unsigned all-erased first=0:800000000000007a last=0:800000000000007a
// CHECK-NEXT: unsigned erased-refill first=1:8000000000000032 last=1:8000000000000032
// CHECK-NEXT: unsigned cleared first=0:800000000000007a last=0:800000000000007a
// CHECK-NEXT: unsigned cleared-refill first=1:8000000000000015 last=1:8000000000000015
// CHECK-NEXT: unsigned assigned-empty first=0:800000000000007a last=0:800000000000007a

// CHECK: string initial first=1:key0a last=1:key1e
// CHECK-NEXT: string grown first=1:key01 last=1:key78
// CHECK-NEXT: string delete-min first=1:key02 last=1:key78
// CHECK-NEXT: string lower-insert first=1:key00 last=1:key78
// CHECK-NEXT: string delete-max first=1:key00 last=1:key77
// CHECK-NEXT: string delete-middle first=1:key00 last=1:key77
// CHECK-NEXT: string copy first=1:key00 last=1:key77
// CHECK-NEXT: string original-change first=1:key02 last=1:key77
// CHECK-NEXT: string copy-change first=1:key00 last=1:key79
// CHECK-NEXT: string original first=1:key02 last=1:key77
// CHECK-NEXT: string all-erased first=0:key7a last=0:key7a
// CHECK-NEXT: string erased-refill first=1:key32 last=1:key32
// CHECK-NEXT: string cleared first=0:key7a last=0:key7a
// CHECK-NEXT: string cleared-refill first=1:key15 last=1:key15
// CHECK-NEXT: string assigned-empty first=0:key7a last=0:key7a

// CHECK: wide initial first=1:10000000000000001000000000000000a last=1:10000000000000001000000000000001e
// CHECK-NEXT: wide grown first=1:100000000000000010000000000000001 last=1:100000000000000010000000000000078
// CHECK-NEXT: wide delete-min first=1:100000000000000010000000000000002 last=1:100000000000000010000000000000078
// CHECK-NEXT: wide lower-insert first=1:100000000000000010000000000000000 last=1:100000000000000010000000000000078
// CHECK-NEXT: wide delete-max first=1:100000000000000010000000000000000 last=1:100000000000000010000000000000077
// CHECK-NEXT: wide delete-middle first=1:100000000000000010000000000000000 last=1:100000000000000010000000000000077
// CHECK-NEXT: wide copy first=1:100000000000000010000000000000000 last=1:100000000000000010000000000000077
// CHECK-NEXT: wide original-change first=1:100000000000000010000000000000002 last=1:100000000000000010000000000000077
// CHECK-NEXT: wide copy-change first=1:100000000000000010000000000000000 last=1:100000000000000010000000000000079
// CHECK-NEXT: wide original first=1:100000000000000010000000000000002 last=1:100000000000000010000000000000077
// CHECK-NEXT: wide all-erased first=0:10000000000000001000000000000007a last=0:10000000000000001000000000000007a
// CHECK-NEXT: wide erased-refill first=1:100000000000000010000000000000032 last=1:100000000000000010000000000000032
// CHECK-NEXT: wide cleared first=0:10000000000000001000000000000007a last=0:10000000000000001000000000000007a
// CHECK-NEXT: wide cleared-refill first=1:100000000000000010000000000000015 last=1:100000000000000010000000000000015
// CHECK-NEXT: wide assigned-empty first=0:10000000000000001000000000000007a last=0:10000000000000001000000000000007a
