// RUN: talos -O1 %s -o %t
// RUN: %t +OUT=%t.data | FileCheck %s --match-full-lines

// IEEE 1800-2023 21.3.4.3 (lrm-2023.txt:44292-44296, 44315-44318).
// Exhausting the input before the first conversion yields EOF. A matching
// failure or exhaustion after a successful suppressed conversion yields 0.
// CHECK: empty=-1 whitespace=-1 raw=-1 mismatch=0 suppressed=0 data=77
// CHECK-NEXT: matched=1 data=99
// CHECK-NEXT: scope=1 path=top
// CHECK-NEXT: prefix=-1 mismatch=0 dynamic=-1:-1:0 data=99
// CHECK-NEXT: literal-only=-1:-1 empty-format=0:0
// CHECK-NEXT: aggregate=-1:0 dynamic=-1:0 value=45:67
// CHECK-NEXT: exact=1:1 value=31323334:35363738
// CHECK-NEXT: file-prefix=-1 mismatch=0 dynamic=-1:-1:0 data=99
// CHECK-NEXT: file-literal-only=-1:-1 empty-format=0:0
// CHECK-NEXT: file-aggregate=-1:0 dynamic=-1:0 value=45:67
// CHECK-NEXT: file-exact=1:1 value=31323334:35363738
// CHECK-NEXT: file-suppressed=0:0 data=99

module top;
  string format = "%d";
  string path, output_path, exact_input;
  struct { bit [31:0] a; bit [31:0] b; } pair = '{45, 67};
  int descriptor, prefix, dynamic_prefix, literal_only, dynamic_literal_only;
  int empty_format, dynamic_empty_format, short_raw, dynamic_suppressed;
  int dynamic_partial, dynamic_raw, exact_raw, dynamic_exact;
  int dynamic_empty_prefix, dynamic_mismatch;

  function automatic int open_input(string contents);
    int fd = $fopen(output_path, "w");
    $fwrite(fd, "%s", contents);
    $fclose(fd);
    return $fopen(output_path, "r");
  endfunction
  int data = 77;
  int empty, whitespace, raw, mismatch, suppressed, matched, scope;
  initial begin
    empty = $sscanf("", "%d", data);
    whitespace = $sscanf(" \t", format, data);
    raw = $sscanf("", "%u", data);
    mismatch = $sscanf("bad", "%d", data);
    suppressed = $sscanf("12", "%*d%d", data);
    $display("empty=%0d whitespace=%0d raw=%0d mismatch=%0d suppressed=%0d data=%0d",
             empty, whitespace, raw, mismatch, suppressed, data);
    matched = $sscanf("99", "%d", data);
    $display("matched=%0d data=%0d", matched, data);
    scope = $sscanf("", "%m", path);
    $display("scope=%0d path=%s", scope, path);
    format = "ab%d";
    prefix = $sscanf("ab", "ab%d", data);
    mismatch = $sscanf("x", "ab%d", data);
    dynamic_empty_prefix = $sscanf("", format, data);
    dynamic_prefix = $sscanf("ab", format, data);
    dynamic_mismatch = $sscanf("x", format, data);
    $display("prefix=%0d mismatch=%0d dynamic=%0d:%0d:%0d data=%0d",
             prefix, mismatch, dynamic_empty_prefix, dynamic_prefix,
             dynamic_mismatch, data);
    format = "abc";
    literal_only = $sscanf("", "abc");
    dynamic_literal_only = $sscanf("", format);
    // An empty format attempts no directive, so Talos returns zero.
    format = "";
    empty_format = $sscanf("", "");
    dynamic_empty_format = $sscanf("", format);
    $display("literal-only=%0d:%0d empty-format=%0d:%0d", literal_only,
             dynamic_literal_only, empty_format, dynamic_empty_format);
    raw = $sscanf("", "%u", pair);
    short_raw = $sscanf("1234", "%u", pair);
    format = "%u";
    dynamic_raw = $sscanf("", format, pair);
    dynamic_partial = $sscanf("1234", format, pair);
    // Talos assigns a raw aggregate only after reading all of its leaves.
    $display("aggregate=%0d:%0d dynamic=%0d:%0d value=%0d:%0d", raw, short_raw,
             dynamic_raw, dynamic_partial, pair.a, pair.b);
    exact_input = $sformatf("%u%u", 32'h31323334, 32'h35363738);
    exact_raw = $sscanf(exact_input, "%u", pair);
    pair = '{45, 67};
    dynamic_exact = $sscanf(exact_input, format, pair);
    $display("exact=%0d:%0d value=%h:%h", exact_raw, dynamic_exact, pair.a,
             pair.b);
    pair = '{45, 67};

    if (!$value$plusargs("OUT=%s", output_path))
      $fatal(0, "missing output path");
    descriptor = open_input("ab");
    prefix = $fscanf(descriptor, "ab%d", data);
    $fclose(descriptor);
    descriptor = open_input("x");
    mismatch = $fscanf(descriptor, "ab%d", data);
    $fclose(descriptor);
    format = "ab%d";
    descriptor = open_input("ab");
    dynamic_prefix = $fscanf(descriptor, format, data);
    $fclose(descriptor);
    descriptor = open_input("x");
    dynamic_mismatch = $fscanf(descriptor, format, data);
    $fclose(descriptor);
    descriptor = open_input("");
    dynamic_empty_prefix = $fscanf(descriptor, format, data);
    $display("file-prefix=%0d mismatch=%0d dynamic=%0d:%0d:%0d data=%0d",
             prefix, mismatch, dynamic_empty_prefix, dynamic_prefix,
             dynamic_mismatch, data);
    format = "abc";
    literal_only = $fscanf(descriptor, "abc");
    dynamic_literal_only = $fscanf(descriptor, format);
    format = "";
    empty_format = $fscanf(descriptor, "");
    dynamic_empty_format = $fscanf(descriptor, format);
    $display("file-literal-only=%0d:%0d empty-format=%0d:%0d", literal_only,
             dynamic_literal_only, empty_format, dynamic_empty_format);
    raw = $fscanf(descriptor, "%u", pair);
    format = "%u";
    dynamic_raw = $fscanf(descriptor, format, pair);
    $fclose(descriptor);
    descriptor = open_input("1234");
    short_raw = $fscanf(descriptor, "%u", pair);
    $fclose(descriptor);
    descriptor = open_input("1234");
    dynamic_partial = $fscanf(descriptor, format, pair);
    $fclose(descriptor);
    $display("file-aggregate=%0d:%0d dynamic=%0d:%0d value=%0d:%0d", raw,
             short_raw, dynamic_raw, dynamic_partial, pair.a, pair.b);
    descriptor = open_input(exact_input);
    exact_raw = $fscanf(descriptor, "%u", pair);
    $fclose(descriptor);
    pair = '{45, 67};
    descriptor = open_input(exact_input);
    dynamic_exact = $fscanf(descriptor, format, pair);
    $fclose(descriptor);
    $display("file-exact=%0d:%0d value=%h:%h", exact_raw, dynamic_exact, pair.a,
             pair.b);
    descriptor = open_input("12");
    suppressed = $fscanf(descriptor, "%*d%d", data);
    $fclose(descriptor);
    descriptor = open_input("12");
    format = "%*d%d";
    dynamic_suppressed = $fscanf(descriptor, format, data);
    $fclose(descriptor);
    $display("file-suppressed=%0d:%0d data=%0d", suppressed, dynamic_suppressed,
             data);
    $finish;
  end
endmodule
