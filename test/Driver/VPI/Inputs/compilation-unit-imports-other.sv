package import_origin;
  int shared;
  int unused_explicit;
  int qualified_only;
  wire [1:0] wire_value;
  typedef enum int {READY = 19, UNSEEN = 20} status_t;
  enum int {ANON_READY = 21} anonymous_status;
  nettype logic [1:0] payload_t;
  function int from_origin(); return READY; endfunction
endpackage

package import_facade;
  import import_origin::from_origin;
  export import_origin::from_origin;
  parameter int OTHER = 7;
  parameter int UNUSED = 8;
endpackage

import import_facade::*;
import import_origin::shared;
int other_global;
function int use_other();
  return from_origin() + OTHER + shared;
endfunction
