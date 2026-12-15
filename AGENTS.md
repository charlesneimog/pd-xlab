# Project conventions

## Object documentation

In `src/docs/objects.json`, document the supported values of each float control.
Use `min` and `max` for inclusive bounds, `unit` for units, and `values` for
switches or numbered choices. Give the meaning of each choice, such as
`0 = off` and `1 = on`. Use `range` for exclusive bounds, limits that depend
on another setting, or inputs with no fixed bounds. Describe clamping,
rounding, or special values when they affect how to use the control.
List message arguments in the order they are sent and mark optional values
with `optional`.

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


