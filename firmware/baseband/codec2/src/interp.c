#include "codec2_internal.h"
#include "interp.h"

void interp_Wo(
    model_t *interp,              /* interpolated model params */
    const model_t *restrict prev, /* previous frames model params */
    const model_t *restrict next  /* next frames model params */
)
{
    /* trap corner case where voicing est is probably wrong */
    if (interp->voiced && !prev->voiced && !next->voiced)
    {
        interp->voiced = 0;
    }

    /* Wo depends on voicing of this and adjacent frames */
    if (interp->voiced)
    {
        if (prev->voiced && next->voiced)
            interp->Wo = (prev->Wo + next->Wo) / 2;
        if (!prev->voiced && next->voiced)
            interp->Wo = next->Wo;
        if (prev->voiced && !next->voiced)
            interp->Wo = prev->Wo;
    }
    else
    {
        interp->Wo = W0_MIN;
    }

    interp->L = PI_Q24 / interp->Wo;
}

int32_t interp_energy(
    int32_t prev_e, /* previous energy, log2 */
    int32_t next_e  /* next energy, log2 */
)
{
    return (prev_e + next_e) / 2;
}

void interpolate_lsp(
    int *interp,              /* interpolated LSPs */
    const int *restrict prev, /* prev LSPs */
    const int *restrict next  /* next LSPs */
)
{
    for (int i = 0; i < LPC_ORD; i++)
        interp[i] = (prev[i] + next[i]) / 2;
}
