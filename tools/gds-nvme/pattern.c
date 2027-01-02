#include <stdio.h>
int main(void){unsigned x[16384];for(unsigned i=0;i<2048;i++){for(unsigned j=0;j<16384;j++)x[j]=(i*16384+j)*2654435761u;if(fwrite(x,sizeof x,1,stdout)!=1)return 1;}return 0;}
