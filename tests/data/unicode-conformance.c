/* Official Unicode 16 normalization test, compacted to its five data columns.
   The associated Unicode license is in third_party/unicode/LICENSE.txt. */
static int test_units(char *text,uint16_t *units,size_t *length){
    size_t count=0;char *at=text;
    while(*at){
        while(*at==' '||*at=='\t'||*at=='\r'||*at=='\n')at++;
        if(!*at)break;
        char *end=NULL;unsigned long value=strtoul(at,&end,16);
        if(end==at||value>0x10FFFFUL||count+2>512)return 0;
        if(value<0x10000)units[count++]=(uint16_t)value;
        else{value-=0x10000;units[count++]=(uint16_t)(0xD800+(value>>10));units[count++]=(uint16_t)(0xDC00+(value&0x3FF));}
        at=end;
    }
    *length=count;return 1;
}
int main(void){
    FILE *file=fopen("unicode-corpus.txt","rb");if(!file)return 2;
    char line[4096];size_t cases=0;
    while(fgets(line,sizeof(line),file)){
        if(line[0]=='#'||line[0]=='\n'||line[0]=='\r')continue;
        uint16_t data[5][512];size_t lengths[5];VStr values[5];char *field=line;
        for(size_t i=0;i<5;i++){
            char *separator=strchr(field,';');
            if(i<4){if(!separator)return 3;*separator=0;}
            if(!test_units(field,data[i],&lengths[i]))return 4;
            values[i].len=lengths[i];values[i].data=data[i];
            if(i<4)field=separator+1;
        }
        for(int form=0;form<4;form++)for(size_t input=0;input<5;input++){
            size_t target=form==0?(input<3?1:3):form==1?(input<3?2:4):form==2?3:4;
            VStr *actual=vr_unicode_normalize(&values[input],form);
            int good=actual->len==values[target].len&&(!actual->len||memcmp(actual->data,values[target].data,actual->len*sizeof(uint16_t))==0);
            vr_str_drop(actual);
            if(!good){fprintf(stderr,"Unicode normalization mismatch at case %zu, form %d, input %zu\n",cases,form,input);fclose(file);return 5;}
        }
        cases++;
    }
    int failed=ferror(file);fclose(file);if(failed||cases!=19965)return 6;
    vr_runtime_end();puts("UNICODE_CONFORMANCE_19965_OK");return 0;
}
