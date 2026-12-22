// A named event that the design assigns has storage. A module, an interface, a
// generate block and a package can each have several of them, in any order
// (IEEE 1800-2023 15.5.5, 37.12, 37.27).
package shared;
  event second, first;
  function void assign_events();
    first = null;
    second = first;
  endfunction
endpackage
interface bus;
  event second, first;
  function void assign_events();
    first = null;
    second = first;
  endfunction
endinterface
module top;
  event plain, second, first;
  bus i();
  if (1) begin : g
    event second, first;
    initial begin
      first = null;
      second = plain;
    end
  end
  import "DPI-C" context function void walk();
  initial begin
    first = null;
    second = plain;
    shared::assign_events();
    i.assign_events();
    walk();
    $display("done");
  end
endmodule
