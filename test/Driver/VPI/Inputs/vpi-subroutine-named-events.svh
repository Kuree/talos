// IEEE 1800-2023 37.27, 37.41 and 37.43. A named event declared in a task or
// function is listed by that subroutine. A static one is storage of the
// module and reports vpiAutomatic 0; vpi_put_value triggers the event it
// holds. An automatic one belongs to the frames of the subroutine and
// reports vpiAutomatic 1, also with no live frame. vpiReturn gives a variable,
// so a function returning an event has none. A subroutine can list both
// kinds. Such designs were refused with "not a legal non-containment
// traversal" or "embedded design database failed validation".
module top;
  event ev;
  int hits;
  function event pick(); pick = ev; endfunction
  function automatic event pick_auto(); return ev; endfunction
  task automatic work(); event local_ev; ->local_ev; endtask
  task keep(); event kept; kept = ev; endtask
  task automatic both(); event fresh; static event held; ->fresh; ->held; endtask
  always @(ev) hits++;
  import "DPI-C" context function void walk();
  import "DPI-C" context function void put(input string name);
  initial begin
    keep();
    work();
    both();
    $display("%0d %0d", pick() == ev, pick_auto() == ev);
    walk();
    put("top.keep.kept");
    #1 $display("hits=%0d", hits);
    put("top.pick.pick");
    #1 $display("hits=%0d", hits);
  end
endmodule
