# Citation: VARIANT types carried by the codec (WP-1.4, DA-004)

Source of truth for the value types a VARIANT can hold: the Windows SDK headers on the build laptop, version **10.0.26100.0**. They are read, not copied.

| Source | Place | What it establishes |
|---|---|---|
| `Include/10.0.26100.0/shared/wtypes.h` | Comment block "VARENUM usage key", lines 775–831 | Which `VT_` codes may appear in a VARIANT ([V]) and which may appear in a safe array ([S]). Their numeric values are in `enum VARENUM`, from line 833 |
| `Include/10.0.26100.0/um/oaidl.h` | `struct tagVARIANT`, lines 476–540 | The VARIANT union has `llVal` and `ullVal` members, so VT_I8 and VT_UI8 values can be stored in a VARIANT. The usage-key comment in wtypes.h predates them and does not mark them [V] |
| `Include/10.0.26100.0/um/oaidl.h` | `struct tagSAFEARRAY` and `tagSAFEARRAYBOUND`, lines 277–281 and 373–381 | A safe array has a number of dimensions, and an element count and a lower bound per dimension |
| `Include/10.0.26100.0/shared/wtypes.h` | `struct tagDEC`, line 692 onward | The fields of DECIMAL: scale, sign, Hi32, Lo64 |

## The set the codec carries

- **Scalars:**
  - VT_EMPTY, VT_NULL;
  - VT_I1, VT_UI1, VT_I2, VT_UI2, VT_I4, VT_UI4, VT_I8, VT_UI8, VT_INT, VT_UINT;
  - VT_R4, VT_R8, VT_CY, VT_DATE, VT_BSTR, VT_BOOL, VT_ERROR, VT_DECIMAL.
- **Arrays:** VT_ARRAY combined with any of the scalar types above except VT_EMPTY and VT_NULL, and also VT_ARRAY | VT_VARIANT, whose elements are themselves values of this list (nesting limited).

## Not carried, because they cannot be tunnelled

These are refused with the tunnel error "type not supported":

- interface pointers (VT_DISPATCH, VT_UNKNOWN);
- VT_RECORD (user-defined types need the type library on both sides);
- VT_BYREF (a pointer into the client's memory).

## Still to do (VR-1)

The OPC DA specifications define which of these types an OPC server may use. That subset is transcribed in WP-2.2, with its citation, once the owner has the specifications to hand. The codec carries a superset, which is safe: a type the specification does not allow simply never occurs.
