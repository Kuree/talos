// RUN: %target_clang %target_pic -c \
// RUN:   %S/Inputs/dpi_null_string_impl.c -I%resource_dir/include -o %t.o
// RUN: %talos -O0 -o %t.native %s %t.o
// RUN: %t.native | FileCheck %s

// IEEE 1800-2023 H.8.10 has C supply "a valid and initialized const char*
// address" for a string result or copy-out, and H.8.10.1 applies the same to
// string members of aggregates. UVM's DPI code and other simulators return
// NULL for an empty string, so Talos reads a null C string as "" wherever one
// enters SystemVerilog.
module dpi_null_string;
  typedef struct {
    int id;
    string label;
  } tagged_t;

  import "DPI-C" function string null_result();
  import "DPI-C" function void null_output(output string value);
  import "DPI-C" function void null_inout(inout string value);
  import "DPI-C" function void null_member(output tagged_t value);
  import "DPI-C" context function void export_null();

  function void take(input string value);
    $display("export len=%0d [%s]", value.len(), value);
  endfunction
  export "DPI-C" take_string = function take;

  function void take_inout(inout string value);
    $display("export inout len=%0d [%s]", value.len(), value);
  endfunction
  export "DPI-C" take_inout_string = function take_inout;

  initial begin
    string value;
    tagged_t entry;
    value = "set";
    value = null_result();
    $display("result len=%0d [%s]", value.len(), value);
    value = "set";
    null_output(value);
    $display("output len=%0d [%s]", value.len(), value);
    value = "set";
    null_inout(value);
    $display("inout len=%0d [%s]", value.len(), value);
    entry = '{1, "set"};
    null_member(entry);
    $display("member id=%0d len=%0d [%s]", entry.id, entry.label.len(),
             entry.label);
    export_null();
  end
endmodule

// CHECK: result len=0 []
// CHECK-NEXT: output len=0 []
// CHECK-NEXT: inout len=0 []
// CHECK-NEXT: member id=5 len=0 []
// CHECK-NEXT: export len=0 []
// CHECK-NEXT: export inout len=0 []
