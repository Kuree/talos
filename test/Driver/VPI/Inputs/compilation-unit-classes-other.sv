package shared;
  class Message #(string Tag = "");
  endclass
  mailbox#(Message#("mail.one::south")) label_channel;

  class Label #(string Text = "");
    int value = 6;

    class Nested #(string Format = "");
      int value = 9;
    endclass
  endclass

  class Wrapper #(type T = int);
    static int calls = 0;
    T value;

    class Nested;
    endclass

    function int run(int amount);
      calls += amount;
      return calls;
    endfunction
  endclass

  class Outer #(type T = int);
    static int calls = 0;
    T value;

    function int run(int amount);
      calls += amount;
      return calls;
    endfunction
  endclass
endpackage

program;
  class ProgramItem;
    int value = 15;
  endclass

  function automatic int program_value();
    ProgramItem item = new;
    return item.value;
  endfunction
endprogram

program other_program(output logic [31:0] result);
  initial result = program_value();
endprogram

class Item;
  int value = 10;
  static int calls = 20;
  extern function int run(int amount);

  class Nested;
    int value = 3;
  endclass
endclass

function int Item::run(int amount);
  calls += amount;
  return value + calls;
endfunction

class Generic #(int P = 3);
  int value = P + 10;
endclass

module other_unit;
  function automatic int read_values();
    Item item = new;
    Item::Nested nested_item = new;
    Generic#(4) generic_item = new;
    shared::Wrapper#(Item) wrapped = new;
    shared::Outer#(shared::Wrapper#(Item)::Nested) outer_item = new;
    mailbox#(Item) channel = new(1);
    std::weak_reference#(Item) weak_item = new(item);
    Item received;
    if (!channel.try_put(item) || !channel.try_get(received) ||
        received != item || weak_item.get() != item)
      $fatal;
    return item.run(1) + nested_item.value + generic_item.value +
           wrapped.run(10) + outer_item.run(100);
  endfunction
endmodule
