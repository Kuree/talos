// XFAIL: *
// IEEE 1800-2023 8.23 (lrm-2023.txt:12591–12607): the class scope operator selects the class's member despite a same-named method in another class.
// Slang 12.2.0+0 reports "unknown class or package 'Helper'".
// RUN: talos --std=1800-2023 -emit-slang %s -o %t

class Helper;
  static function int value(); return 11; endfunction
endclass
class Caller;
  function int Helper(); return Helper::value(); endfunction
endclass
module top;
  Caller caller = new;
  initial void'(caller.Helper());
endmodule
