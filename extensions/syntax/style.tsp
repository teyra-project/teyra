groups style
target Pressable
size radius padding width height gap borderWidth
color background color border
opacity opacity
float scale rotation translateX translateY
target Button
size radius padding width height size focusWidth flex
color background color focusColor
bool bold italic
opacity opacity
size scale
states hover focused focusVisible pressed loading disabled
animate background color focusColor focusWidth radius scale opacity
target Text
size size width flex
color color
bool bold italic
opacity opacity
animate color opacity
target Checkbox
size radius size width flex focusWidth
color color accent boxColor focusColor markColor disabledColor
bool bold italic
states hover focused focusVisible checked pressed readOnly disabled
animate color accent boxColor focusColor markColor focusWidth radius
target TextInput
size size width flex padding radius focusWidth
color color background placeholderColor selectionColor focusColor
opacity opacity
states hover focused focusVisible empty readOnly disabled
animate color background placeholderColor selectionColor focusColor focusWidth radius opacity
target Row
size padding gap radius width height flex maxWidth borderWidth widthPercent
color background border
animate background border borderWidth radius
target Column
include Row
size minWidth
animate background border borderWidth radius
target Dialog
size width padding gap radius margin borderWidth
color background border dim
animate background border borderWidth radius dim
target Panel
include Column
