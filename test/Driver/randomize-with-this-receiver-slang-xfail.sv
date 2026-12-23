// XFAIL: *
// RUN: %talos -emit-slang %s -o /dev/null

// IEEE 1800-2023 18.7.1: in an inline constraint, this is the object whose
// randomize() is called. Slang v12.2 takes it for the first name of the
// receiver, here the array and the enclosing object.
module top;
  class Item;
    rand int y;
  endclass
  class Holder;
    Item item = new;
  endclass
  Item items[2];
  Holder holder = new;
  initial begin
    items[1] = new;
    void'(items[1].randomize() with { this.y == 4; });
    void'(holder.item.randomize() with { this.y == 5; });
  end
endmodule
