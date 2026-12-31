// XFAIL: *
// RUN: talos -O3 %s -o %t && %t | FileCheck %s

// A coverpoint option is a member of an unpacked struct (19.10, 13.5.2).
// slang rejects it as a ref actual.
// CHECK: saved
module top;
  bit b;
  covergroup G;
    cp: coverpoint b;
  endgroup
  G g = new;
  function automatic void set(ref string s); s = "saved"; endfunction
  initial begin
    set(g.cp.option.comment);
    $display("%s", g.cp.option.comment);
  end
endmodule
