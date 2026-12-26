groups style
profile selectors
export animation
target Pressable
size radius padding width height gap borderWidth
color background color border
opacity opacity
float scale rotation translateX translateY
target Button
size radius padding width height size focusWidth flex
color background color focusColor
size fontWeight lineHeight
float letterSpacing
bool bold italic
opacity opacity
float x y
size scale
states hover focused focusVisible pressed loading disabled
animate background color focusColor focusWidth radius scale opacity x y
part label color color size size bold bold italic italic fontWeight fontWeight letterSpacing letterSpacing lineHeight lineHeight
part focus color focusColor width focusWidth
part surface background background radius radius padding padding
target Text
size size width flex
color color
size fontWeight lineHeight
float letterSpacing
bool bold italic
opacity opacity
animate color opacity
target Checkbox
size radius size width flex focusWidth
color color accent boxColor focusColor markColor disabledColor
size fontWeight lineHeight
float letterSpacing
bool bold italic
states hover focused focusVisible checked pressed readOnly disabled
animate color accent boxColor focusColor markColor focusWidth radius
part label color color size size bold bold italic italic fontWeight fontWeight letterSpacing letterSpacing lineHeight lineHeight
part indicator background boxColor accent accent radius radius
part mark color markColor
part focus color focusColor width focusWidth
target TextInput
size size width flex padding radius focusWidth
color color background placeholderColor selectionColor focusColor
opacity opacity
states hover focused focusVisible empty readOnly disabled
animate color background placeholderColor selectionColor focusColor focusWidth radius opacity
part placeholder color placeholderColor
part selection background selectionColor
part focus color focusColor width focusWidth
part input color color size size padding padding
part surface background background radius radius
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
part backdrop background dim
part panel background background radius radius padding padding border border borderWidth borderWidth gap gap
target Panel
include Column
target Select
size size optionHeight menuGap triggerPadding width flex
color background border color disabledColor accent focusColor activeColor contentBackground itemBackground itemColor
states focused expanded selected active disabled readOnly
animate background border color accent focusColor contentBackground itemBackground itemColor
part trigger background background border border color color padding triggerPadding size size
part content background contentBackground gap menuGap
part item background itemBackground color itemColor height optionHeight
part mark color accent
part focus color focusColor
