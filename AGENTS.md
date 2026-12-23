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

Define helpers and object callbacks as methods on the registered class in
every `.pd_lua` file. Use `function object:helper(...)` and call methods
with `self:helper(...)`.

The class methods must follow this order:

1. `object:initialize`
2. `object:in_X_methods`
3. `object:mouse_interactions`
4. `object:paint`

Between methods, add:

```lua
-- ─────────────────────────────────────
```

## Pure Data C and C++ objects

In every `.c` and `.cpp` file, follow this declaration and function order
after the includes and preprocessor definitions:

1. Class declaration (`static t_class *object_class;`)
2. Object structure (`typedef struct`)
3. Helper functions and message methods (`object_method`)
4. Perform routine (`object_perform`)
5. DSP method (`object_dsp`)
6. Constructor (`object_new`)
7. Destructor (`object_free`)
8. Setup function (`object_setup`)

Omit sections that do not apply to the object.

Between functions and structure definitions, add:

```c
// ─────────────────────────────────────
```
Also never use empty line between the line and the function definition.

### General conventions

- Never use anonymous namespaces in C++.
- Use `static` for file-local functions and variables.
- Use `extern "C"` for the setup function in C++.
- Keep the setup function at the end of the file.
- Register all Pd methods inside the setup function.
- Use the object name as a prefix for Pd callbacks.
- Keep helper functions close to the methods that use them.
- Avoid unnecessary forward declarations.
- Avoid unnecessary code duplication.
- Prefer simple, explicit implementations over complex abstractions.
- Avoid templates, lambdas, and unnecessary C++ abstractions.
- Prefer C for Pure Data objects. Use C++ when required by external
  libraries or existing implementations.

### DSP conventions

- Never allocate or free memory inside the perform routine.
- Avoid blocking operations, file I/O, and console output inside the
  perform routine.
- Precompute coefficients whenever possible.
- Handle sample rate and block size changes in the DSP method.
- Release all dynamically allocated resources in the destructor.
- Avoid redundant calculations inside the sample processing loop.

### Constants and object parameters

- Do not redefine constants already provided by Pure Data, standard
  libraries, or project headers.
- Use existing mathematical constants, such as `M_PI`, when available.
- Avoid hardcoded limits, arbitrary constants, and magic numbers.
- Do not use `constexpr`, `#define`, or global variables for values
  that should be configurable by the user.
- Store configurable parameters in the object's structure.
- Expose configurable parameters through creation arguments, Pd
  messages, or both, whenever appropriate.
- Allocate memory dynamically according to the object's configuration
  during construction or safe reconfiguration.
- Use compile-time constants only when required by the implementation.
- Document any unavoidable fixed limits and explain their purpose.

For example, the maximum number of bore modes and reed modes should
be configurable per instance instead of being hardcoded as
`MAX_BORE_MODES` and `MAX_REED_MODES`.
