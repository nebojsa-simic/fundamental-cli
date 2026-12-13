---
name: fundamental-collections
description: Collections with Fundamental Library - arrays, hashmaps, sets, trees
license: MIT
compatibility: Complements fundamental-expert skill
metadata:
  author: fundamental-library
  version: "1.0"
  category: data-structures
  related: fundamental-memory
---

# Fundamental Library - Collections Skill

I provide copy-paste examples for using collections in the Fundamental Library.

---

## Quick Reference

| Collection | Type Definition | Operations |
|------------|----------------|------------|
| Dynamic Array | `DEFINE_ARRAY_TYPE(T)` | create, push, get, pop, destroy |
| HashMap | `HashMap` + hash/equals | put, put_if_absent, get, contains, remove, for_each |
| Set | `IntSet`, `StringSet` | add, contains, remove |
| RB-Tree | `IntRBTree`, `StringRBTree` | insert, search, delete |

**See Also:** [fundamental-memory](fundamental-memory.md) for allocation

---

## Task: Define Dynamic Array Type

Create a type-safe dynamic array.

```c
#include "array/array.h"

// Define array type for integers
DEFINE_ARRAY_TYPE(int)

// Define array type for custom structs
typedef struct {
    int id;
    char name[64];
} Item;

DEFINE_ARRAY_TYPE(Item)
```

**Key Points:**
- Creates `intArray`, `ItemArray` types (the macro pastes its argument verbatim)
- Generates type-safe functions: `fun_array_int_*`, `fun_array_item_*`
- Must call corresponding destroy function to free memory

---

## Task: Use Dynamic Array

Create, populate, and iterate an array.

```c
#include "array/array.h"
#include "console/console.h"

DEFINE_ARRAY_TYPE(int)

void array_example(void)
{
    // Create array
    intArrayResult array_result = fun_array_int_create(16);  // Initial capacity
    if (fun_error_is_error(array_result.error)) {
        return;
    }
    intArray *array = &array_result.value;
    
    // Push elements
    fun_array_int_push(array, 10);
    fun_array_int_push(array, 20);
    fun_array_int_push(array, 30);
    
    // Get element
    int value = fun_array_int_get(array, 1);  // Returns 20

    // Get length
    size_t len = fun_array_int_size(array);  // Returns 3

    // Iterate
    for (size_t i = 0; i < len; i++) {
        int item = fun_array_int_get(array, i);
        // ... process item ...
    }

    // Destroy (REQUIRED - frees memory)
    fun_array_int_destroy(array);
}
```

**Key Points:**
- Always call `destroy()` when done
- Array grows automatically as you push (capacity doubles)
- There is no pop/remove operation; build a new array for a shorter one
- `get` and `set` bounds-check and return `ERROR_CODE_INVALID_INDEX` for an
  index >= count; the typed `fun_array_int_get` helper discards the error and
  returns 0, so use `fun_array_get` when you must distinguish "missing" from 0
- `fun_array_int_create(0)` floors capacity at 1 and allocates immediately

---

## Task: Use HashMap (String Keys, Int Values)

Store and retrieve key-value pairs with the generic `HashMap` API. The map
stores the key/value bytes you pass in; for `char *` keys, the hash and equals
functions must dereference the stored pointer.

```c
#include "fundamental/hashmap/hashmap.h"

static uint64_t string_key_hash(const void *key)
{
    return fun_hash_string(*(const char *const *)key);
}

static bool string_key_equals(const void *k1, const void *k2)
{
    return fun_equals_string(*(const char *const *)k1,
                             *(const char *const *)k2);
}

void hashmap_string_int_example(void)
{
    HashMapResult map_result = fun_hashmap_create(
        sizeof(char *), sizeof(int), 16, string_key_hash, string_key_equals);
    if (fun_error_is_error(map_result.error)) {
        return;
    }
    HashMap *map = &map_result.value;

    // Put a value (the key pointer must outlive the map)
    const char *port_key = "port";
    int port_value = 5432;
    fun_hashmap_put(map, &port_key, &port_value);

    // Get value
    int port = 0;
    ErrorResult value_result = fun_hashmap_get(map, &port_key, &port);
    if (fun_error_is_ok(value_result.error)) {
        // port == 5432
    }

    // Check if key exists
    bool exists = false;
    fun_hashmap_contains(map, &port_key, &exists);

    // Remove and destroy
    fun_hashmap_remove(map, &port_key);
    fun_hashmap_destroy(map);
}
```

---

## Task: Use HashMap (String Keys, String Values)

Store string key-value pairs with the same generic API; only the value size
changes. Reuse `string_key_hash`/`string_key_equals` from the previous example
(or restate them in this block).

```c
#include "fundamental/hashmap/hashmap.h"

void hashmap_string_string_example(void)
{
    HashMapResult map_result = fun_hashmap_create(
        sizeof(char *), sizeof(char *), 16, string_key_hash, string_key_equals);
    if (fun_error_is_error(map_result.error)) {
        return;
    }
    HashMap *map = &map_result.value;

    // Put string values (pointers must outlive the map)
    const char *host_key = "host";
    const char *host_value = "localhost";
    fun_hashmap_put(map, &host_key, &host_value);

    // Get value
    const char *host = NULL;
    ErrorResult value = fun_hashmap_get(map, &host_key, &host);
    if (fun_error_is_ok(value.error)) {
        // host == "localhost"
    }

    fun_hashmap_destroy(map);
}
```

**Key Points:**
- HashMap copies the pointer slot but NOT the pointed-to string contents
- Ensure the strings outlive the hashmap (or use owned strings)
- String-key hash/equals helpers must dereference the stored `char *` slot

---

## Task: Insert Only If Absent (First-Wins)

`fun_hashmap_put()` replaces an existing value. `fun_hashmap_put_if_absent()`
keeps the first one, which is what layered configuration and duplicate INI keys
need.

```c
#include "fundamental/hashmap/hashmap.h"

void hashmap_first_wins_example(void)
{
    HashMapResult map_result = fun_hashmap_create(
        sizeof(int), sizeof(int), 16, fun_hash_int, fun_equals_int);
    if (fun_error_is_error(map_result.error))
        return;

    HashMap *map = &map_result.value;
    int key = 1;
    int first = 10;
    int second = 99;

    // Absent key: value == true, map size becomes 1
    boolResult inserted = fun_hashmap_put_if_absent(map, &key, &first);

    // Present key: value == false, stored value is still 10
    boolResult duplicate = fun_hashmap_put_if_absent(map, &key, &second);

    (void)inserted;
    (void)duplicate;

    fun_hashmap_destroy(map);
}
```

Typed maps generate the same helper:

```c
DEFINE_HASHMAP_TYPE(int, int)

void hashmap_first_wins_typed_example(void)
{
    intintHashMapResult created = fun_hashmap_int_int_create(16);
    if (fun_error_is_error(created.error))
        return;

    // Returns boolResult: true on insert, false when the key already exists
    boolResult inserted = fun_hashmap_int_int_put_if_absent(&created.value, 1, 10);

    fun_hashmap_int_int_destroy(&created.value);
}
```

**Key Points:**
- Present key: `value == false`, nothing is allocated, stored bytes are
  untouched. Absent key: allocation plus copy, `value == true`.
- `value` is `false` on every error: `ERROR_CODE_NULL_POINTER`,
  `ERROR_CODE_HASHMAP_FULL` (map left unchanged) and
  `ERROR_CODE_HASHMAP_DESTROYED`.
- A zeroed or destroyed map makes `put`, `put_if_absent`, `get`, `contains` and
  `remove` return `ERROR_CODE_HASHMAP_DESTROYED` instead of crashing; `size()`
  returns `0` and `for_each()` is a successful no-op.
- Typed `_get` helpers discard the error and return `0` for both a missing key
  and an unusable map; call `fun_hashmap_get()` when the two must be told apart.
- `DEFINE_HASHMAP_STRING_KEY` hashes the key pointer, not the string; for
  content-keyed string maps define hash/equals as shown in the String-keys task
  above.

---

## Task: Iterate HashMap

Visit all key-value pairs with `fun_hashmap_for_each()`. Iteration order is
unspecified, and the callback receives the map's stored key/value pointers.

```c
#include "fundamental/hashmap/hashmap.h"
#include "fundamental/console/console.h"
#include "fundamental/string/string.h"

// Return true to continue, false to stop early (still a successful walk)
static bool print_int_pair(const void *key, const void *value, void *context)
{
    (void)context;
    char buf[32];

    fun_console_write("Key: ");
    fun_string_from_int(*(const int *)key, 10, buf, sizeof(buf));
    fun_console_write_line(buf);

    fun_console_write("Value: ");
    fun_string_from_int(*(const int *)value, 10, buf, sizeof(buf));
    fun_console_write_line(buf);

    return true;
}

void hashmap_iterate_example(void)
{
    HashMapResult map_result = fun_hashmap_create(
        sizeof(int), sizeof(int), 16, fun_hash_int, fun_equals_int);
    if (fun_error_is_error(map_result.error))
        return;

    HashMap *map = &map_result.value;
    int key = 1;
    int value = 10;
    fun_hashmap_put(map, &key, &value);

    ErrorResult walk = fun_hashmap_for_each(map, print_int_pair, NULL);
    // walk.code == ERROR_CODE_NO_ERROR for a full or early-stopped walk

    fun_hashmap_destroy(map);
}
```

**Key Points:**
- `fun_hashmap_for_each()` is the generic traversal API; there is no
  index-based `get_at()` or `count()` iteration API.
- Do not mutate or destroy the map while the walk is running; removing an entry
  from the callback is a use-after-free.
- NULL map or callback reports `ERROR_CODE_NULL_POINTER`.

---

## Task: Use Set

Store unique values.

```c
#include "set/set.h"

void set_example(void)
{
    // Create set
    IntSetResult set_result = fun_set_int_create(16);
    IntSet *set = &set_result.value;
    
    // Add elements
    fun_set_int_add(set, 1);
    fun_set_int_add(set, 2);
    fun_set_int_add(set, 3);
    fun_set_int_add(set, 2);  // Duplicate - ignored
    
    // Check membership
    boolResult contains = fun_set_int_contains(set, 2);
    if (contains.value) {
        // 2 is in the set
    }
    
    // Remove element
    fun_set_int_remove(set, 1);
    
    // Get count
    size_t count = fun_set_int_count(set);  // 2
    
    // Destroy
    fun_set_int_destroy(set);
}
```

**String Set:**
```c
StringSetResult set_result = fun_set_string_create(16);
fun_set_string_add(&set_result.value, "apple");
fun_set_string_add(&set_result.value, "banana");
fun_set_string_contains(&set_result.value, "apple");
fun_set_string_destroy(&set_result.value);
```

---

## Task: Use Red-Black Tree

Sorted key-value storage.

```c
#include "rbtree/rbtree.h"

void rbtree_example(void)
{
    // Create tree
    IntRBTreeResult tree_result = fun_rbtree_int_create();
    IntRBTree *tree = &tree_result.value;
    
    // Insert
    fun_rbtree_int_insert(tree, 50);
    fun_rbtree_int_insert(tree, 30);
    fun_rbtree_int_insert(tree, 70);
    fun_rbtree_int_insert(tree, 20);
    
    // Search
    boolResult found = fun_rbtree_int_search(tree, 30);
    if (found.value) {
        // Found 30 in tree
    }
    
    // Delete
    fun_rbtree_int_delete(tree, 20);
    
    // Destroy
    fun_rbtree_int_destroy(tree);
}
```

**String RB-Tree:**
```c
StringRBTreeResult tree_result = fun_rbtree_string_create();
fun_rbtree_string_insert(&tree_result.value, "banana");
fun_rbtree_string_insert(&tree_result.value, "apple");
fun_rbtree_string_search(&tree_result.value, "apple");
fun_rbtree_string_destroy(&tree_result.value);
```

---

## Memory Management

**CRITICAL: Always destroy collections**

❌ **Memory leak:**
```c
intArrayResult r = fun_array_int_create(16);
// ... use array ...
// Forgot to destroy - LEAK!
```

✅ **Correct:**
```c
intArrayResult r = fun_array_int_create(16);
// ... use array ...
fun_array_int_destroy(&r.value);  // Always free
```

**Destroy on error paths too:**
```c
intArrayResult r = fun_array_int_create(16);
if (some_error) {
    fun_array_int_destroy(&r.value);  // Free before return
    return 1;
}
// ... use array ...
fun_array_int_destroy(&r.value);
```

---

## See Also

- **[fundamental-memory.md](fundamental-memory.md)** - Memory allocation patterns
- **[array/array.h](../../include/array/array.h)** - Dynamic arrays API
- **[hashmap/hashmap.h](../../include/hashmap/hashmap.h)** - Hash maps API
- **[set/set.h](../../include/set/set.h)** - Sets API
- **[rbtree/rbtree.h](../../include/rbtree/rbtree.h)** - Red-black trees API
