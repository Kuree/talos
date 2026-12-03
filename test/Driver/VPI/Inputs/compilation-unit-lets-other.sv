localparam int BASE = 2;
let unit_closed() = BASE + 5;
let unit_direct() = BASE;
let unit_sum(int left, int right = BASE, untyped extra = 2) =
  left + right + extra;
let unit_echo(untyped x) = x;
let unit_template(untyped first, untyped second = first,
                  int mix = second + BASE) = first ? first + mix : -second;

module other_scope;
  function int check_values();
    return unit_closed() + unit_sum(1);
  endfunction
  function int check_template();
    return unit_template(2);
  endfunction
endmodule
