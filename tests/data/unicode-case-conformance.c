/* Official Unicode 16 default case mappings; see third_party/unicode/LICENSE.txt. */
static int case_points(char *text,uint16_t *units,size_t *length){
    char *at=text;size_t count=0;
    while(*at){
        while(*at==' '||*at=='\t'||*at=='\r'||*at=='\n')at++;if(!*at)break;
        char *end=NULL;unsigned long code=strtoul(at,&end,16);
        if(end==at||code>0x10FFFFUL||count+2>32)return 0;
        if(code<0x10000)units[count++]=(uint16_t)code;
        else{code-=0x10000;units[count++]=(uint16_t)(0xD800+(code>>10));units[count++]=(uint16_t)(0xDC00+(code&0x3FF));}
        at=end;
    }
    *length=count;return 1;
}
static int case_equals(const uint16_t *input,size_t length,const uint16_t *expected,size_t expected_len,int mode){
    VStr source={length,(uint16_t *)input};VStr *actual=vr_unicode_case_map(&source,mode);
    int same=actual->len==expected_len&&(!expected_len||memcmp(actual->data,expected,expected_len*sizeof(uint16_t))==0);
    vr_str_drop(actual);return same;
}
int main(void){
    FILE *file=fopen("case-mappings.txt","rb");if(!file)return 2;
    char line[1024];size_t cases=0;
    while(fgets(line,sizeof(line),file)){
        if(line[0]=='#'||line[0]=='\n'||line[0]=='\r')continue;
        char *fields[4];fields[0]=line;
        for(size_t i=0;i<3;i++){char *separator=strchr(fields[i],';');if(!separator)return 3;*separator=0;fields[i+1]=separator+1;}
        uint16_t source[32];size_t source_len=0;if(!case_points(fields[0],source,&source_len))return 4;
        for(int mode=0;mode<3;mode++){
            uint16_t expected[32];size_t length=0;if(!case_points(fields[mode+1],expected,&length))return 5;
            if(!length){memcpy(expected,source,source_len*sizeof(uint16_t));length=source_len;}
            if(!case_equals(source,source_len,expected,length,mode)){fprintf(stderr,"case mapping mismatch at row %zu, mode %d\n",cases,mode);fclose(file);return 6;}
        }
        cases++;
    }
    int failed=ferror(file);fclose(file);if(failed||cases!=2981)return 7;
    uint16_t greek[]={0x039F,0x03A3},greek_expected[]={0x03BF,0x03C2};
    uint16_t ignored[]={0x0041,0x03A3,0x0345},ignored_expected[]={0x0061,0x03C2,0x0345};
    uint16_t no_before[]={0x02B0,0x03A3},no_before_expected[]={0x02B0,0x03C3};
    if(!case_equals(greek,2,greek_expected,2,0)||!case_equals(ignored,3,ignored_expected,3,0)||!case_equals(no_before,2,no_before_expected,2,0))return 8;
    size_t count=100003;uint16_t *long_text=malloc(count*sizeof(uint16_t));if(!long_text)return 9;
    long_text[0]='A';long_text[1]=0x03A3;for(size_t i=2;i<count-1;i++)long_text[i]=0x0301;long_text[count-1]='B';
    VStr input={count,long_text};VStr *actual=vr_unicode_case_map(&input,0);
    int ok=actual->len==count&&actual->data[0]=='a'&&actual->data[1]==0x03C3&&actual->data[count-1]=='b';
    vr_str_drop(actual);free(long_text);if(!ok)return 10;
    vr_runtime_end();puts("UNICODE_CASE_2981_OK");return 0;
}
