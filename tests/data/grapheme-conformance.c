/* Unicode 16 GraphemeBreakTest, with offsets converted to UTF-16 code units.
   The associated Unicode license is in third_party/unicode/LICENSE.txt. */
static int test_grapheme_points(char *text,uint16_t *units,size_t *length){
    char *at=text;size_t count=0;
    while(*at){
        while(*at==' '||*at=='\t'||*at=='\r'||*at=='\n')at++;if(!*at)break;
        char *end=NULL;unsigned long code=strtoul(at,&end,16);
        if(end==at||code>0x10FFFFUL||count+2>256)return 0;
        if(code<0x10000)units[count++]=(uint16_t)code;
        else{code-=0x10000;units[count++]=(uint16_t)(0xD800+(code>>10));units[count++]=(uint16_t)(0xDC00+(code&0x3FF));}
        at=end;
    }
    *length=count;return 1;
}
static int test_grapheme_offsets(char *text,int32_t *offsets,size_t *length){
    char *at=text;size_t count=0;
    while(*at){
        while(*at==' '||*at=='\t'||*at=='\r'||*at=='\n')at++;if(!*at)break;
        char *end=NULL;long value=strtol(at,&end,10);
        if(end==at||value<0||value>INT32_MAX||count>=256)return 0;
        offsets[count++]=(int32_t)value;at=end;
    }
    *length=count;return 1;
}
int main(void){
#ifdef VEYRA_ALLOCATION_TESTS
    uint16_t example[]={0x0065,0x0301};VStr sample={2,example};size_t before=test_total_allocations;
    if(vr_unicode_grapheme_count(&sample)!=1||before!=test_total_allocations)return 9;
#endif
    FILE *file=fopen("grapheme-corpus.txt","rb");if(!file)return 2;
    char line[2048];size_t cases=0;
    while(fgets(line,sizeof(line),file)){
        if(line[0]=='#'||line[0]=='\n'||line[0]=='\r')continue;
        char *separator=strchr(line,';');if(!separator)return 3;*separator=0;
        uint16_t units[256];size_t length=0,count=0;int32_t expected[256];
        if(!test_grapheme_points(line,units,&length)||!test_grapheme_offsets(separator+1,expected,&count))return 4;
        VStr text={length,units};VArr *actual=vr_unicode_grapheme_boundaries(&text);
        int good=actual->len==count&&actual->width==8&&vr_unicode_grapheme_count(&text)==(int32_t)(count-1);
        for(size_t i=0;good&&i<count;i++){int32_t value;memcpy(&value,actual->data+i*actual->width,sizeof(value));if(value!=expected[i])good=0;}
        vr_arr_drop(actual);
        if(!good){fprintf(stderr,"Unicode grapheme mismatch at case %zu\n",cases);fclose(file);return 5;}
        cases++;
    }
    int failed=ferror(file);fclose(file);if(failed||cases!=1093)return 6;
    uint16_t *long_text=malloc(100001*sizeof(uint16_t));if(!long_text)return 7;
    long_text[0]='a';for(size_t i=1;i<100001;i++)long_text[i]=0x0301;
    VStr stress={100001,long_text};VArr *bounds=vr_unicode_grapheme_boundaries(&stress);
    int stress_ok=vr_unicode_grapheme_count(&stress)==1&&bounds->len==2;
    vr_arr_drop(bounds);free(long_text);if(!stress_ok)return 8;
    vr_runtime_end();puts("GRAPHEME_CONFORMANCE_1093_OK");return 0;
}
