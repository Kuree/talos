package p;
  int same;
  int imported;
  class LocalClass;
  endclass
endpackage

`ifdef JOIN_UNITS
  int other;
  function int other_fn(input int base, output int observed);
    static int count = 20;
    observed = count++;
    return base + observed;
  endfunction
`else
  int same;
  parameter int WHICH = 22;
  typedef enum int {THERE = 2} Word;
  class OtherClass;
  endclass
  function int local_fn(input int base, output int observed);
    static int count = 20;
    observed = count++;
    return base + observed;
  endfunction
`endif

module second_scope;
  function int call_unit_fn(input int base, output int observed);
`ifdef JOIN_UNITS
    return $unit::other_fn(base, observed);
`else
    return $unit::local_fn(base, observed);
`endif
  endfunction
endmodule
