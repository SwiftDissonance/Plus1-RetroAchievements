# How to write a drop table row

For the Drop tables page and the `/droptable` commands. Which table to change, and how to save it, is in server-admin.md, "Drop tables".

## The basics

A row looks like this:

```
<kind> <row> <values...>
```

- **Kind:** `enemy`, `own`, `area` or `object`. Each is explained below.
- **Row:** the row's number, as shown in the list.
- **Values:** separated by spaces, in the order given below.

**Items** are 8-digit codes such as `03010000`, or `-` for none. The Item spawner page and `/items <text>` find an item's code by its name.

**Chances** go from 0 to 50000. **Divide by 500 to get a percentage:** 5000 is 10%, 25000 is 50% and 50000 is always.

**Running totals.** In `own`, `area` and `object` rows, one roll decides between several items, so each number is a running total. An item's chance is its number minus the number before it:

| Numbers | Chances |
| --- | --- |
| 9000, 18000, 27000 | 18%, 18%, 18%, and 46% nothing |
| 10000, 10000, 50000 | 20%, 0%, 80% |
| 5000, 15000, 30000 | 10%, 20%, 30%, and 40% nothing |

"What it drops" in the window, and `/droptable show`, give every chance as a percentage, so you can check your numbers there.

## enemy: what an enemy drops

```
enemy <row>  <own> <area> <meseta>  <r1> <r2> <r3> <r4> <r5>  <least> <most>  <rare 1> <rare 2> <rare 3> <rare 4> <rare 5>
```

| Value | What it is |
| --- | --- |
| own, area, meseta | the chance of the enemy's own item, of an item from the area's list, and of meseta. Each has its own roll, in that order. The first to win is the drop. |
| r1-r5 | the chances of the five rare items, which are tried before all of that |
| least, most | how much meseta |
| rare 1-5 | the five rare items |

Example:

```
enemy 1  5000 5000 15000  4000 2000 400 450 250  40 80  01060102 01060302 01040F03 01040F03 01060902
```

- Rare item 1 has a chance of 8%, rare item 2 of 4%, and so on.
- If no rare item drops: the enemy's own item 10%, an area item 9% (10% of the 90% that is left), 40 to 80 meseta 24.3%, and nothing 56.7%.

A stronger version of an enemy can have a row of its own.

## own: an enemy's own item

```
own <row>  <item 1> <item 2> <item 3>  <t1> <t2>
```

One roll: item 1 up to t1, item 2 up to t2, and item 3 for the rest.

Example: `own 12  03010000 03010100 03010200  25000 40000` gives 50%, 30% and 20%.

## area: the area's item list

```
area <row>  <item>  <t1> <t2> <t3> <t4> <t5> <t6> <t7> <t8> <t9> <t10>
```

All the `area` rows together are one list. The ten numbers are for the enemy's level:

| t1 | t2 | t3 | t4 | t5 | t6 | t7 | t8 | t9 | t10 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1-24 | 25-49 | 50-74 | 75-99 | 100-124 | 125-149 | 150-174 | 175-199 | 200-224 | 225+ |

The running totals go **down the rows**: a row's chance is its number minus the number of the row above. The last row gets whatever is left.

Example:

```
area 0  0A010000  5000 5000 5000 5000 5000 5000 5000 5000 5000 5000
area 1  0A020000  10000 10000 10000 10000 10000 10000 10000 10000 10000 10000
...
```

Row 0 has 10%, and so does row 1. Raising a row's number takes chance away from the row below it.

## object: boxes and other breakable objects

```
object <row>  <a1> <a2> <a3> <t1> <t2> <t3>  <b1> <b2> <b3> <t1> <t2> <t3>  <c1> ... <t3>  <d1> ... <t3>
```

There are four kinds of box, and each has its own group of six values: three items, then their three running totals. Above the last total, the box is empty.

- `03010200 03010100 03010000 9000 18000 27000` in a group gives 18% each, and 46% nothing.
- `03010000 - - 50000 0 0` in a group always gives that item.

## Changing part of a row

`/droptable set <tables> <kind> <row> <field> <values>` changes one part and leaves the rest. The row can be a range (`3-7`) or `all`.

| Kind | Field and values |
| --- | --- |
| `enemy` | `kinds <own> <area> <meseta>` |
| `enemy` | `rares <r1> <r2> <r3> <r4> <r5>` |
| `enemy` | `rareitems <item> <item> <item> <item> <item>` |
| `enemy` | `meseta <least> <most>` |
| `own` | `items <item 1> <item 2> <item 3>` |
| `own` | `chances <t1> <t2>` |
| `area` | `items <item>` |
| `area` | `chances <t1> ... <t10>` |
| `object` | `items <box kind 1-4> <item> <item> <item>` |
| `object` | `chances <box kind 1-4> <t1> <t2> <t3>` |
| any | `row <all its values>` |

Example: every enemy of table 622 drops a Heart Key Spellstone:

```
/droptable set 622 enemy all kinds 50000 0 0
/droptable set 622 enemy all rares 0 0 0 0 0
/droptable set 622 own all items 03040500 - -
/droptable set 622 own all chances 50000 50000
```
