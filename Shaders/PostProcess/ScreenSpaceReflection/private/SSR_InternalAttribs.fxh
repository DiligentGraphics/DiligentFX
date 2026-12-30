#ifndef _SSR_INTERNAL_ATTRIBS_FXH_
#define _SSR_INTERNAL_ATTRIBS_FXH_

struct SSRInternalAttribs
{
    // Last depth mip generated for this frame.
    uint MaxHierarchyMip   DEFAULT_VALUE(SSR_DEPTH_HIERARCHY_MAX_MIP);
    BOOL ResetAccumulation DEFAULT_VALUE(FALSE);
    uint Padding0          DEFAULT_VALUE(0);
    uint Padding1          DEFAULT_VALUE(0);
};

#ifdef CHECK_STRUCT_ALIGNMENT
    CHECK_STRUCT_ALIGNMENT(SSRInternalAttribs);
#endif

#endif // _SSR_INTERNAL_ATTRIBS_FXH_
