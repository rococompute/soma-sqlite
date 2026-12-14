external read_request : unit -> string = "db_request"
external writable : unit -> bool = "db_writable"
external open_database : unit -> unit = "db_open"
external execute : bool -> string -> string = "db_execute"
external persist : unit -> unit = "db_persist"
let reply result = Printf.printf "DB-BEGIN\n%sDB-COMMIT\n%!" result
