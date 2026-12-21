// IEEE 1800-2023 37.12 and 37.27. A static named event declared in a named
// block is listed by that block, which is its scope, like a static variable
// there. The enclosing task or module used to list it instead. A class method
// lists the events of its blocks, which VPI does not list.
module top;
  event me;
  task automatic work();
    begin : blk
      static event kept;
      event local_ev;
      static event idle;
      static event arr[2];
      kept = me;
      ->local_ev;
      begin : inner
        static event deep;
        deep = me;
      end
    end
  endtask
  initial begin : ib
    event first;
    first = me;
  end
  initial fork : fk
    event forked;
  join
  class C;
    static task automatic method();
      begin : blk
        static event held;
        ->held;
      end
    endtask
  endclass
  import "DPI-C" context function void walk();
  initial begin
    work();
    C::method();
    #1 walk();
  end
endmodule
