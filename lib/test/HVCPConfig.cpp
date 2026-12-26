#include "HVCP.h"
#include "stdlib.h"
#include "stdio.h"
#include "string.h"
#include "errno.h"

static void HVCPConfig_Usage(const char *name)
{
    fprintf(stderr,"Usage: %s <device> [-g <group>] [-m <0|1>]\n",name);
    fprintf(stderr,"       no -g/-m: query the current configuration\n");
}

static int HVCPConfig_ParseGroup(const char *text,ULONG *group)
{
    char *end=NULL;
    errno=0;
    unsigned long value=strtoul(text,&end,10);
    if(errno!=0 || end==text || *end!='\0' || value>0xFFFFFFFFUL)
    {
        return -1;
    }
    *group=(ULONG)value;
    return 0;
}

int main(int argc,const char *argv[])
{
    if(argc < 2)
    {
        HVCPConfig_Usage(argv[0]);
        return -1;
    }
    const char *device=argv[1];
    if(argc == 2)
    {
        HVCP_CONFIG config;
        if(HVCP_GetConfig(device,&config)!=0)
        {
            DWORD error=GetLastError();
            fprintf(stderr,"HVCP_GetConfig failed: GetLastError=%lu\n",(unsigned long)error);
            return -1;
        }
        printf("%s: Group=%lu MultipleOpen=%s Size=%lu\n",device,(unsigned long)config.Group,config.MultipleOpen==TRUE?"TRUE":"FALSE",(unsigned long)config.Size);
        return 0;
    }

    HVCP_CONFIG_SET set;
    memset(&set,0,sizeof(set));
    set.Size=sizeof(HVCP_CONFIG_SET);
    bool has_group=false;
    bool has_multiple=false;
    ULONG group=0;
    BOOL multiple_open=FALSE;
    for(int i=2;i<argc;i++)
    {
        if(strcmp(argv[i],"-g")==0 && i+1<argc)
        {
            if(has_group || HVCPConfig_ParseGroup(argv[++i],&group)!=0)
            {
                HVCPConfig_Usage(argv[0]);
                return -1;
            }
            has_group=true;
        }
        else if(strcmp(argv[i],"-m")==0 && i+1<argc)
        {
            if(has_multiple)
            {
                HVCPConfig_Usage(argv[0]);
                return -1;
            }
            const char *value=argv[++i];
            if(strcmp(value,"0")==0)
            {
                multiple_open=FALSE;
            }
            else if(strcmp(value,"1")==0)
            {
                multiple_open=TRUE;
            }
            else
            {
                HVCPConfig_Usage(argv[0]);
                return -1;
            }
            has_multiple=true;
        }
        else
        {
            HVCPConfig_Usage(argv[0]);
            return -1;
        }
    }
    if(!has_group && !has_multiple)
    {
        HVCPConfig_Usage(argv[0]);
        return -1;
    }
    if(has_group)
    {
        set.Flags|=HVCP_CONFIG_SET_GROUP;
        set.Group=group;
    }
    if(has_multiple)
    {
        set.Flags|=HVCP_CONFIG_SET_MULTIPLE_OPEN;
        set.MultipleOpen=multiple_open;
    }
    if(HVCP_SetConfig(device,&set)!=0)
    {
        DWORD error=GetLastError();
        fprintf(stderr,"HVCP_SetConfig failed: GetLastError=%lu\n",(unsigned long)error);
        return -1;
    }
    printf("%s: set succeeded (Flags=%lu)\n",device,(unsigned long)set.Flags);
    return 0;
}
