/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * test_media_transport.c - Media transport tests
 *
 * Exercises card identity checks and extent access during asynchronous media
 * sessions.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define TIKU_S31_SD_ASYNC_ENABLE 1
#include <arch/esp32s31/tiku_mfs_block_arch.c>

/*---------------------------------------------------------------------------*/
/* PRIVATE STATE                                                             */
/*---------------------------------------------------------------------------*/

static unsigned opened,closed,begins,reads,refuse,fail_io,wrong_card;
static unsigned writes,syncs,authorized,cancel_busy;
static uint32_t physical;
static void *destination;

/*---------------------------------------------------------------------------*/
/* TEST SUPPORT                                                              */
/*---------------------------------------------------------------------------*/

int tiku_s31_sd_open_begin(tiku_s31_sd_async_t *op,tiku_s31_sdcard_t *card)
{
    assert(!opened);opened=1;++begins;*op=(tiku_s31_sd_async_t){.state=1,.card=card};
    *card=(tiku_s31_sdcard_t){.sectors=32768};card->cid[0]=(uint8_t)(wrong_card?2:1);return 1;
}
static unsigned verifies,sync_opens,refuse_verify;
static uint64_t now_ticks;
int tiku_s31_sd_verify_begin(tiku_s31_sd_async_t *op,tiku_s31_sdcard_t *card)
{ if(refuse_verify)return TIKU_S31_SD_INVALID;assert(opened && card);++verifies;*op=(tiku_s31_sd_async_t){.state=6,.card=card};card->cid[0]=(uint8_t)(wrong_card?2:1);return 1; }
uint64_t tiku_s31_time(void) { return now_ticks; }
int tiku_s31_sdcard_open(tiku_s31_sdcard_t *card)
{ assert(!opened);opened=1;++sync_opens;*card=(tiku_s31_sdcard_t){.sectors=32768};card->cid[0]=1;return 0; }
int tiku_s31_sdcard_clock(tiku_s31_sdcard_t *card,uint32_t hz) { assert(opened && card && hz==4000000);return 0; }
int tiku_s31_sd_clock_begin(tiku_s31_sd_async_t *op,tiku_s31_sdcard_t *card,uint32_t hz)
{ assert(opened && card==op->card && hz==4000000);op->state=2;return 1; }
int tiku_s31_sd_read_begin(tiku_s31_sd_async_t *op,tiku_s31_sdcard_t *card,uint32_t lba,void *out)
{ assert(opened && card==op->card);op->state=3;physical=lba;destination=out;++reads;return 1; }
int tiku_s31_sdcard_write_enable(tiku_s31_sdcard_t *card,uint64_t first,uint64_t count)
{ assert(opened && card && first==100 && count==1000);authorized=1;return 0; }
int tiku_s31_sd_write_begin(tiku_s31_sd_async_t *op,tiku_s31_sdcard_t *card,uint32_t lba,const void *in)
{ assert(opened && authorized && card==op->card);op->state=4;physical=lba;destination=(void *)in;++writes;return 1; }
int tiku_s31_sd_sync_begin(tiku_s31_sd_async_t *op,tiku_s31_sdcard_t *card)
{ assert(opened && authorized && card==op->card);op->state=5;++syncs;return 1; }
int tiku_s31_sd_poll(tiku_s31_sd_async_t *op)
{
    assert(opened && op->state);
    if(refuse)return TIKU_S31_SD_INVALID;
    if(fail_io){op->state=opened=0;++closed;return TIKU_S31_SD_IO;}
    if(op->state==3)memset(destination,(uint8_t)physical,512);
    op->state=0;return 0;
}
int tiku_s31_sdcard_close(tiku_s31_sdcard_t *card)
{ (void)card;assert(opened);opened=0;++closed;return 0; }
int tiku_s31_sd_cancel(tiku_s31_sd_async_t *op)
{ assert(opened && op->state);if(cancel_busy){--cancel_busy;return TIKU_S31_SD_BUSY;}opened=op->state=0;++closed;return 0; }
int tiku_s31_sdcard_read(uint32_t lba,void *out,void *card)
{ (void)lba;(void)out;(void)card;assert(0);return -1; }
int tiku_s31_sdcard_write(uint32_t lba,const void *in,tiku_s31_sdcard_t *card)
{ (void)lba;(void)in;(void)card;assert(0);return -1; }
int tiku_s31_sdcard_sync(tiku_s31_sdcard_t *card) { (void)card;assert(0);return -1; }
void tiku_watchdog_arch_kick(void) { assert(0); }

/*---------------------------------------------------------------------------*/
/* TEST CASES                                                                */
/*---------------------------------------------------------------------------*/

int main(void)
{
    tiku_s31_mfs_block_t backend;tiku_s31_mfs_async_t op;
    const uint32_t cid[4]={0,0,0,0x01000000};
    assert(!tiku_s31_mfs_block_init(&backend,100,1000,cid,4000000));
    uint8_t output[4096];memset(output,0xaa,sizeof output);
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1 && backend.active==2);
    refuse=1;assert(tiku_s31_mfs_async_poll(&op)==TIKU_MFS_ARG && backend.active==2 && opened);refuse=0;
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op));
    assert(backend.block.read(&backend,0,1,output)==TIKU_MFS_ARG);
    assert(tiku_s31_mfs_block_release(&backend)==TIKU_MFS_ARG);
    assert(tiku_s31_mfs_async_read(&op,995,8,output)==TIKU_MFS_ARG);
    assert(tiku_s31_mfs_async_read(&op,0,9,output)==TIKU_MFS_ARG);
    assert(tiku_s31_mfs_async_read(&op,7,8,output)==1 && physical==107);
    for(unsigned i=0;i<8;i++)assert(tiku_s31_mfs_async_poll(&op)==(i==7?0:1));
    for(unsigned i=0;i<4096;i++)assert(output[i]==107+i/512);
    assert(begins==1 && reads==8 && opened && !closed);
    assert(tiku_s31_mfs_async_read(&op,999,1,output)==1 && physical==1099);
    assert(!tiku_s31_mfs_async_poll(&op) && !tiku_s31_mfs_async_close(&op) && !backend.active && !opened);
    wrong_card=1;
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);
    assert(tiku_s31_mfs_async_poll(&op)==TIKU_MFS_STALE && !backend.active && !opened);wrong_card=0;
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1 && !tiku_s31_mfs_async_close(&op));
    assert(!backend.active && !opened);
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);fail_io=1;
    assert(tiku_s31_mfs_async_poll(&op)==TIKU_MFS_IO && !backend.active && !opened);fail_io=0;
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op));
    assert(tiku_s31_mfs_async_read(&op,1,1,output)==1 && !tiku_s31_mfs_async_close(&op));
    assert(!backend.active && !opened);
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op));
    assert(tiku_s31_mfs_async_write(&op,7,1,output)==TIKU_MFS_ARG);
    assert(tiku_s31_mfs_async_sync(&op)==TIKU_MFS_ARG && !authorized);
    assert(!tiku_s31_mfs_async_write_enable(&op) && backend.active==3 && authorized);
    assert(tiku_s31_mfs_async_write(&op,999,2,output)==TIKU_MFS_ARG);
    assert(tiku_s31_mfs_async_write(&op,0,9,output)==TIKU_MFS_ARG);
    assert(tiku_s31_mfs_async_write(&op,7,8,output)==1 && physical==107);
    for(unsigned i=0;i<8;i++)assert(tiku_s31_mfs_async_poll(&op)==(i==7?0:1));
    assert(writes==8 && physical==114);
    assert(tiku_s31_mfs_async_sync(&op)==1 && !tiku_s31_mfs_async_poll(&op) && syncs==1);
    assert(tiku_s31_mfs_async_write(&op,0,1,output)==1);cancel_busy=2;
    assert(tiku_s31_mfs_async_close(&op)==TIKU_MFS_BUSY && opened && backend.active==3);
    assert(tiku_s31_mfs_async_close(&op)==TIKU_MFS_BUSY && opened && backend.active==3);
    assert(!tiku_s31_mfs_async_close(&op) && !backend.active && !opened);
    backend.first=32767;
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);
    assert(tiku_s31_mfs_async_poll(&op)==TIKU_MFS_STALE && !backend.active && !opened);
    /* A finished read session is parked: the card stays open, and the next
     * acquire reads its CID again instead of power-cycling it. */
    assert(!tiku_s31_mfs_block_init(&backend,100,1000,cid,4000000));
    begins=closed=reads=verifies=0;authorized=0;
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op));
    assert(tiku_s31_mfs_async_read(&op,1,1,output)==1 && !tiku_s31_mfs_async_poll(&op));
    now_ticks=1000;
    assert(!tiku_s31_mfs_async_park(&op) && backend.parked && !backend.active && opened && !closed);
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1 && backend.active==2 && !backend.parked);
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op));
    assert(begins==1 && verifies==1 && opened && !closed);
    assert(tiku_s31_mfs_async_read(&op,2,1,output)==1 && !tiku_s31_mfs_async_poll(&op) && physical==102);
    /* Another card answering at the next acquire is refused and closed. */
    assert(!tiku_s31_mfs_async_park(&op) && backend.parked);
    wrong_card=1;
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);
    assert(tiku_s31_mfs_async_poll(&op)==TIKU_MFS_STALE && !backend.active && !backend.parked &&
           !opened && closed==1);
    wrong_card=0;
    /* Expiry closes a parked session once the linger has passed, not before. */
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op));
    now_ticks=5000;assert(!tiku_s31_mfs_async_park(&op) && backend.parked);
    now_ticks=5999;assert(!tiku_s31_mfs_async_expire(&backend,1000) && backend.parked && opened);
    now_ticks=6000;assert(!tiku_s31_mfs_async_expire(&backend,1000) && !backend.parked && !opened && closed==2);
    /* A write-enabled session is closed, not parked. */
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op));
    assert(!tiku_s31_mfs_async_write_enable(&op) && backend.active==3);
    assert(!tiku_s31_mfs_async_park(&op) && !backend.parked && !backend.active && !opened && closed==3);
    /* The synchronous path closes a parked session before it opens the card. */
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op));
    assert(!tiku_s31_mfs_async_park(&op) && backend.parked);
    assert(!tiku_s31_mfs_block_acquire(&backend) && !backend.parked && backend.active==1 &&
           closed==4 && sync_opens==1);
    assert(!tiku_s31_mfs_block_release(&backend) && !backend.active && !opened && closed==5);
    /* A parked card that fails the CID read is power-cycled and identified
     * afresh in the same session; one that refuses it is closed first. */
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1);
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op));
    assert(!tiku_s31_mfs_async_park(&op) && backend.parked);
    unsigned opens=begins,checks=verifies;
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1 && verifies==checks+1);
    fail_io=1;assert(tiku_s31_mfs_async_poll(&op)==1 && begins==opens+1 && opened && closed==6);fail_io=0;
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op) && backend.active==2);
    assert(!tiku_s31_mfs_async_park(&op) && backend.parked);
    refuse_verify=1;
    assert(tiku_s31_mfs_async_acquire(&op,&backend)==1 && closed==7 && begins==opens+2 && !backend.parked);
    refuse_verify=0;
    assert(tiku_s31_mfs_async_poll(&op)==1 && !tiku_s31_mfs_async_poll(&op));
    assert(!tiku_s31_mfs_async_close(&op) && !backend.active && !opened);
    puts("Media transport: retained read session, CID/extent checks, cancellation, refusal ownership "
         "and parked sessions pass");
}
