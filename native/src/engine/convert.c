/* Job orchestration: validation, output naming, dispatch to converters, atomic commit. */
#include "engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

cv_code cv_validate_job(const cv_job *job, cv_error *err) {
    int i;
    if (job->n_inputs < 1) return cv_fail(err, CV_E_INVALID_REQUEST, "a job needs at least one input");
    if (job->n_inputs > 1 && job->target != CV_T_PDF) return cv_fail(err, CV_E_INVALID_REQUEST, "multiple inputs are only allowed for image to PDF");
    for (i = 0; i < job->n_inputs; i++) {
        cv_fileinfo fi; cv_code rc = cv_inspect_one(job->inputs[i], &fi, err);
        if (rc != CV_OK) {
            if (err && !err->path[0]) strncpy(err->path, job->inputs[i], sizeof err->path - 1);
            return rc;
        }
        if (!(fi.targets & CV_TBIT(job->target))) {
            cv_fileinfo_free(&fi);
            cv_fail(err, CV_E_UNSUPPORTED_CONVERSION, "target %s is not available for this file", cv_target_name(job->target));
            if (err) strncpy(err->path, job->inputs[i], sizeof err->path - 1);
            return CV_E_UNSUPPORTED_CONVERSION;
        }
        if (job->n_inputs > 1 && strcmp(fi.kind, "image")) {
            cv_fileinfo_free(&fi);
            return cv_fail(err, CV_E_INVALID_REQUEST, "combined PDF accepts only images");
        }
        cv_fileinfo_free(&fi);
    }
    return CV_OK;
}

static int is_image_target(cv_target t) { return t <= CV_T_ICO; }

cv_code cv_run_job(const cv_job *job, const cv_outspec *out, cv_ctx *ctx, char **output, int *skipped, cv_error *err) {
    cv_fileinfo fi; cv_code rc; cv_outfile of; char *dir = NULL, *stem = NULL; char ext[16]; int skip = 0;
    char namebuf[300];
    *output = NULL; *skipped = 0;
    if ((rc = cv_validate_job(job, err)) != CV_OK) return rc;
    if ((rc = cv_inspect_one(job->inputs[0], &fi, err)) != CV_OK) return rc;
    cv_wic_init_thread();

    /* destination */
    if (out->mode == 1 && out->folder[0]) dir = _strdup(out->folder);
    else dir = cv_dirname(job->inputs[0]);
    if (!dir) { cv_fileinfo_free(&fi); return cv_fail(err, CV_E_INTERNAL, "out of memory"); }
    if (job->n_inputs > 1 && job->opts.pdf.output_name[0]) {
        size_t l;
        strncpy(namebuf, job->opts.pdf.output_name, sizeof namebuf - 1); namebuf[sizeof namebuf - 1] = 0;
        l = strlen(namebuf);
        if (l >= 4 && !_stricmp(namebuf + l - 4, ".pdf")) namebuf[l - 4] = 0;
        if (!namebuf[0]) strcpy(namebuf, "combinado");
        stem = _strdup(namebuf);
    } else if (job->n_inputs > 1) {
        char *s0 = cv_stem(job->inputs[0]);
        _snprintf(namebuf, sizeof namebuf - 1, "%s (combinado)", s0 ? s0 : "documento"); namebuf[sizeof namebuf - 1] = 0;
        free(s0);
        stem = _strdup(namebuf);
    } else stem = cv_stem(job->inputs[0]);
    if (job->target == CV_T_TEXT) strncpy(ext, fi.ext[0] ? fi.ext : "txt", sizeof ext - 1), ext[sizeof ext - 1] = 0;
    else strncpy(ext, cv_target_ext(job->target), sizeof ext - 1), ext[sizeof ext - 1] = 0;

    cv_progress(ctx, 0.0, "queued");
    rc = cv_outfile_begin(&of, dir, stem, ext, out->conflict, job->inputs, job->n_inputs, &skip, err);
    free(dir); free(stem);
    if (rc != CV_OK) { cv_fileinfo_free(&fi); return rc; }
    if (skip) { cv_outfile_free(&of); cv_fileinfo_free(&fi); *skipped = 1; return CV_OK; }

    if (cv_cancelled(ctx)) rc = cv_fail(err, CV_E_CANCELLED, "cancelled");
    else if (is_image_target(job->target)) {
        cv_bitmap bm;
        cv_progress(ctx, 0.1, "decode");
        rc = cv_image_load(job->inputs[0], &job->opts.image, 1, &bm, ctx, err);
        if (rc == CV_OK) {
            if (cv_cancelled(ctx)) rc = cv_fail(err, CV_E_CANCELLED, "cancelled");
            else {
                cv_progress(ctx, 0.6, "encode");
                rc = cv_image_save(&bm, job->target, &job->opts.image, of.tmp_w, ctx, err);
            }
            cv_bitmap_free(&bm);
        }
    } else if (job->target == CV_T_PDF) {
        if (!strcmp(fi.kind, "image")) rc = cv_images_to_pdf(job->inputs, job->n_inputs, &job->opts, of.tmp_w, ctx, err);
        else rc = cv_office_to_pdf(job->inputs[0], ctx ? ctx->lo_path : NULL, of.tmp_w, ctx, err);
    } else if (job->target == CV_T_TEXT) {
        rc = cv_text_convert(job->inputs[0], &job->opts, of.tmp_w, ctx, err);
    } else {
        rc = cv_data_convert(job->inputs[0], fi.format, job->target, &job->opts, of.tmp_w, ctx, err);
    }

    if (rc == CV_OK && cv_cancelled(ctx)) rc = cv_fail(err, CV_E_CANCELLED, "cancelled");
    if (rc == CV_OK) {
        cv_progress(ctx, 0.95, "write");
        rc = cv_outfile_commit(&of, err);
    }
    if (rc != CV_OK) cv_outfile_abort(&of);
    else { *output = of.final_utf8; of.final_utf8 = NULL; }
    cv_outfile_free(&of);
    cv_fileinfo_free(&fi);
    if (rc != CV_OK && err && !err->path[0]) strncpy(err->path, job->inputs[0], sizeof err->path - 1);
    return rc;
}
