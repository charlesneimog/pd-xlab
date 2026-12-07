# Project conventions

## Pure Data Lua objects

Define helpers and object callbacks as methods on the registered class in every `.pd_lua` file. Use `function object:helper(...)` and call methods with `self:helper(...)`.

* The class methods order must be:
    1. `object:initialize`;
    2. `object:in_X_methods`;
    3. `object:mouse_interations`;
    4. `object:paint`;
    
* Between methods add 
```
-- ─────────────────────────────────────
```


