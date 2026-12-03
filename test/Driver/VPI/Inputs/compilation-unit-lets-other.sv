localparam int BASE = 2;
let unit_closed() = BASE + 5;
let unit_direct() = BASE;
let unit_sum(int left, int right = BASE, untyped extra = 2) =
  left + right + extra;

module other_scope;
  function int check_values();
    return unit_closed() + unit_sum(1);
  endfunction
endmodule
