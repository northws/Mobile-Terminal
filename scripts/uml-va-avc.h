/* Rebuild the parameter sets which VA-API separates from AVC slice NALs.
 * Constrained Baseline, progressive 8-bit 4:2:0, no FMO or reordering. */
struct bits { unsigned pos; uint8_t bytes[128]; };
static void bits(struct bits *b, unsigned value, unsigned n) {
    while (n && b->pos < sizeof(b->bytes)*8) {
        b->bytes[b->pos/8] |= ((value >> --n) & 1u) << (7-b->pos%8);
        ++b->pos;
    }
}
static void ue(struct bits *b, unsigned n) {
    unsigned width = 32 - __builtin_clz(n+1);
    bits(b,0,width-1);
    bits(b,n+1,width);
}
static void se(struct bits *b, int n) { ue(b,n > 0 ? 2*n-1 : -2*n); }
static bool append(struct decoder *d, const void *data, size_t n) {
    if (n > sizeof(d->packet)-d->bytes) return false;
    memcpy(d->packet+d->bytes,data,n);
    d->bytes += n;
    return true;
}
static bool parameter(struct decoder *d, uint8_t type, struct bits *b) {
    bits(b,1,1);
    if (b->pos >= sizeof(b->bytes)*8 || !append(d,(uint8_t[]){0,0,0,1,type},5)) return false;
    unsigned zeros=0;
    for (unsigned i=0; i<(b->pos+7)/8; ++i) {
        if (zeros==2 && b->bytes[i]<=3) {
            if (!append(d,(uint8_t[]){3},1)) return false;
            zeros=0;
        }
        if (!append(d,b->bytes+i,1)) return false;
        zeros = b->bytes[i] ? 0 : zeros+1;
    }
    return true;
}
/* VA drops the PPS id. Reject nonzero IDs instead of emitting a PPS the
 * decoder cannot reference. For this bounded frame size the first three
 * Exp-Golomb values fit within 40 bits, without emulation prevention. */
static bool valid_slice(const uint8_t *nal, unsigned n, const VASliceParameterBufferH264 *s, unsigned blocks) {
    if ((nal[0]&0x80) || s->first_mb_in_slice>=blocks) return false;
    struct bits b={0};
    ue(&b,s->first_mb_in_slice);
    unsigned offset=b.pos;
    for (unsigned all=0; all<=5; all+=5) {
        b=(struct bits){0};
        ue(&b,s->first_mb_in_slice); ue(&b,s->slice_type+all); ue(&b,0);
        if (b.pos>(n-1)*8) continue;
        unsigned i=0;
        for (; i<b.pos; ++i) if ((b.bytes[i/8]^nal[1+i/8])&(128u>>(i%8))) break;
        if (i==b.pos) return true;
        if (i<offset) return false;
    }
    return false;
}
/* The deprecated FMO field must still be checked for old VA clients. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
static bool valid_picture(const struct decoder *d) {
    const VAPictureParameterBufferH264 *p=&d->pic;
    const __typeof__(p->seq_fields.bits) seq=p->seq_fields.bits;
    const __typeof__(p->pic_fields.bits) flags=p->pic_fields.bits;
    unsigned w=p->picture_width_in_mbs_minus1+1, h=p->picture_height_in_mbs_minus1+1;
    if (w != (d->w+15)/16 || h != (d->h+15)/16 || seq.chroma_format_idc!=1 ||
        p->bit_depth_luma_minus8 || p->bit_depth_chroma_minus8 || p->num_ref_frames>1 ||
        p->num_slice_groups_minus1 || seq.log2_max_frame_num_minus4>12 || seq.log2_max_pic_order_cnt_lsb_minus4>12 ||
        !seq.frame_mbs_only_flag || seq.residual_colour_transform_flag ||
        (seq.pic_order_cnt_type!=0 && seq.pic_order_cnt_type!=2) || flags.field_pic_flag ||
        flags.weighted_pred_flag || flags.weighted_bipred_idc || flags.transform_8x8_mode_flag ||
        flags.entropy_coding_mode_flag || flags.redundant_pic_cnt_present_flag) return false;
    return true;
}
#pragma GCC diagnostic pop
static bool headers(struct decoder *d) {
    const VAPictureParameterBufferH264 *p=&d->pic;
    const __typeof__(p->seq_fields.bits) seq=p->seq_fields.bits;
    const __typeof__(p->pic_fields.bits) flags=p->pic_fields.bits;
    unsigned w=p->picture_width_in_mbs_minus1+1, h=p->picture_height_in_mbs_minus1+1;
    struct bits b={0};
    bits(&b,66,8); bits(&b,0xc0,8); bits(&b,42,8); ue(&b,0);
    ue(&b,seq.log2_max_frame_num_minus4); ue(&b,seq.pic_order_cnt_type);
    if (!seq.pic_order_cnt_type) ue(&b,seq.log2_max_pic_order_cnt_lsb_minus4);
    ue(&b,p->num_ref_frames); bits(&b,seq.gaps_in_frame_num_value_allowed_flag,1);
    ue(&b,w-1); ue(&b,h-1); bits(&b,1,1); bits(&b,seq.direct_8x8_inference_flag,1);
    bool crop=w*16!=d->w || h*16!=d->h;
    bits(&b,crop,1);
    if (crop) { ue(&b,0); ue(&b,(w*16-d->w)/2); ue(&b,0); ue(&b,(h*16-d->h)/2); }
    bits(&b,0,1);
    if (!parameter(d,0x67,&b)) return false;
    b=(struct bits){0};
    ue(&b,0); ue(&b,0); bits(&b,0,1); bits(&b,flags.pic_order_present_flag,1); ue(&b,0);
    ue(&b,0); ue(&b,0);
    bits(&b,0,3); se(&b,p->pic_init_qp_minus26); se(&b,p->pic_init_qs_minus26); se(&b,p->chroma_qp_index_offset);
    bits(&b,flags.deblocking_filter_control_present_flag,1); bits(&b,flags.constrained_intra_pred_flag,1); bits(&b,0,1);
    return parameter(d,0x68,&b);
}
