// XFAIL: *
// RUN: talos --std=1800-2023 -emit-talos %s -o /dev/null

// IEEE 1800-2023 25.9 permits component access in procedural statements
// (lrm-2023.txt:52886–52890). A concurrent assertion inside an initial block
// is procedural (31401–31421), and an event formal takes an event expression
// (26293–26294). Slang v12.2 diagnoses vif.cb during sequence expansion as a
// dynamic member reference outside procedural code.
interface clock_if;
  logic clk;
  logic value;
  clocking cb @(posedge clk);
    input value;
  endclocking
endinterface

module sva_virtual_interface_clock_formal_xfail;
  clock_if actual();
  virtual clock_if vif = actual;

  sequence sampled(event sampling, logic value);
    @sampling value;
  endsequence

  property forwarded(event sampling, logic value);
    sampled(sampling, value);
  endproperty

  initial begin
    assert property (forwarded(vif.cb, vif.value));
  end
endmodule
