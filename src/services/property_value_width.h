#pragma once
/* MS-OLEPS 定寬純量的資料長度，客體常式與宿主串流編解碼共用。 */
static inline int property_value_width(unsigned type)
{
    switch(type){
    case 0:case 1:return 0;
    case 16:case 17:return 1;
    case 2:case 11:case 18:return 2;
    case 3:case 4:case 10:case 19:case 22:case 23:return 4;
    case 5:case 6:case 7:case 20:case 21:case 64:return 8;
    default:return -1;
    }
}
