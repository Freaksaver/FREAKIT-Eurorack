/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    sd_diskio.c
  * @brief   SD Disk I/O driver
  ******************************************************************************
  * @attention
  *
  * <h2><center>&copy; Copyright (c) 2020 STMicroelectronics.
  * All rights reserved.</center></h2>
  *
  * This software component is licensed by ST under Ultimate Liberty license
  * SLA0044, the "License"; You may not use this file except in compliance with
  * the License. You may obtain a copy of the License at:
  *                             www.st.com/SLA0044
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Note: code generation based on sd_diskio_template_bspv1.c v2.1.4
   as "Use dma template" is disabled. */

/* USER CODE BEGIN firstSection */
/* can be used to modify / undefine following code or add new definitions */
/* USER CODE END firstSection*/

/* Includes ------------------------------------------------------------------*/
#include "ff_gen_drv.h"
#include "sd_diskio.h"
#include "Preset/AvSampleBrowser.h"
#include <string.h>

/* Private typedef -----------------------------------------------------------*/
/* Private define ------------------------------------------------------------*/
/* HAL takes milliseconds here, not the SDMMC peripheral cycle limit. */
#define SD_TIMEOUT 1000u
#define ASP_TIMEOUT 200u

#define SD_DEFAULT_BLOCK_SIZE 512

/*
 * Depending on the use case, the SD card initialization could be done at the
 * application level: if it is the case define the flag below to disable
 * the BSP_SD_Init() call in the SD_Initialize() and add a call to
 * BSP_SD_Init() elsewhere in the application.
 */
/* USER CODE BEGIN disableSDInit */
/* #define DISABLE_SD_INIT */
/* USER CODE END disableSDInit */

/* Private variables ---------------------------------------------------------*/
/* Disk status */
static volatile DSTATUS Stat = STA_NOINIT;

/* Private function prototypes -----------------------------------------------*/
static DSTATUS SD_CheckStatus(BYTE lun);
DSTATUS SD_initialize (BYTE);
DSTATUS SD_status (BYTE);
DRESULT SD_read (BYTE, BYTE*, DWORD, UINT);
#if _USE_WRITE == 1
DRESULT SD_write (BYTE, const BYTE*, DWORD, UINT);
#endif /* _USE_WRITE == 1 */
#if _USE_IOCTL == 1
DRESULT SD_ioctl (BYTE, BYTE, void*);
#endif  /* _USE_IOCTL == 1 */

const Diskio_drvTypeDef  SD_Driver =
{
  SD_initialize,
  SD_status,
  SD_read,
#if  _USE_WRITE == 1
  SD_write,
#endif /* _USE_WRITE == 1 */

#if  _USE_IOCTL == 1
  SD_ioctl,
#endif /* _USE_IOCTL == 1 */
};

/* USER CODE BEGIN beforeFunctionSection */
/* can be used to modify / undefine following code or add new code */
/* USER CODE END beforeFunctionSection */

/* Private functions ---------------------------------------------------------*/

static DSTATUS SD_CheckStatus(BYTE lun)
{
  Stat = STA_NOINIT;

  if(BSP_SD_GetCardState() == MSD_OK)
  {
    Stat &= ~STA_NOINIT;
  }

  return Stat;
}

/**
  * @brief  Initializes a Drive
  * @param  lun : not used
  * @retval DSTATUS: Operation status
  */
DSTATUS SD_initialize(BYTE lun)
{
Stat = STA_NOINIT;

#if !defined(DISABLE_SD_INIT)

  if(BSP_SD_Init() == MSD_OK)
  {
    Stat = SD_CheckStatus(lun);
  }

#else
  Stat = SD_CheckStatus(lun);
#endif

  return Stat;
}

/**
  * @brief  Gets Disk Status
  * @param  lun : not used
  * @retval DSTATUS: Operation status
  */
DSTATUS SD_status(BYTE lun)
{
  return SD_CheckStatus(lun);
}

/* USER CODE BEGIN beforeReadSection */
/* can be used to modify previous code / undefine following code / add new code */
/* USER CODE END beforeReadSection */
/**
  * @brief  Reads Sector(s)
  * @param  lun : not used
  * @param  *buff: Data buffer to store read data
  * @param  sector: Sector address (LBA)
  * @param  count: Number of sectors to read (1..128)
  * @retval DRESULT: Operation result
  */

extern SD_HandleTypeDef hsd1;
enum { ASP_SD_SECTORS = 4 };
static volatile uint8_t aspReadDone;
static _Alignas(32) uint8_t aspSector[ASP_SD_SECTORS * SD_DEFAULT_BLOCK_SIZE];
static uint32_t aspWorstCycles;
static unsigned sampleErrors, diskErrors;

unsigned av_sample_sd_errors(void) { return sampleErrors; }
unsigned av_disk_errors(void) { return diskErrors; }

/* DMA2 can complete before SDMMC1 runs. The F7 HAL DMA completion path
   clears DATAEND but leaves its interrupt enabled in that order. Never let
   an IRQ consume the completion flag of the next polled FatFs transfer. */
static void endDataIrq(void)
{
    __HAL_SD_DISABLE_IT(&hsd1, SDMMC_IT_DATAEND | SDMMC_IT_DCRCFAIL |
                       SDMMC_IT_DTIMEOUT | SDMMC_IT_RXOVERR | SDMMC_IT_TXUNDERR);
    __HAL_SD_CLEAR_FLAG(&hsd1, SDMMC_STATIC_DATA_FLAGS);
    __DSB();
    HAL_NVIC_ClearPendingIRQ(SDMMC1_IRQn);
}

static DRESULT transferFailed(unsigned *errors)
{
    if (*errors < 9999u) ++*errors;
    endDataIrq();
    HAL_SD_Abort(&hsd1);
    /* A rejected read command can clear Context after RX DMA was armed.
       In that case HAL_SD_Abort does not stop that stream itself. */
    if (hsd1.hdmarx && hsd1.hdmarx->State == HAL_DMA_STATE_BUSY)
        HAL_DMA_Abort(hsd1.hdmarx);
    return RES_ERROR;
}

static int cardReady(uint32_t started, uint32_t timeout, int stream)
{
    while (HAL_GetTick() - started < timeout) {
        if (BSP_SD_GetCardState() == MSD_OK) return 1;
        if (hsd1.ErrorCode != HAL_SD_ERROR_NONE) break;
        if (stream) av_sample_sd_service_audio();
    }
    return 0;
}

void BSP_SD_ReadCpltCallback(void) { aspReadDone = 1; }

unsigned av_sample_sd_max_us(void)
{
    return aspWorstCycles / (SystemCoreClock / 1000000u);
}

#ifdef FREAKIT_SAFE5
/* Audio DMA priority 5 may still request a render. Defer SD RX (6),
   SDMMC (7) and PendSV (15) only until CMD17/18 response is consumed.
   Otherwise the completion handler can send CMD12 over a pending R1. */
static uint32_t phasePeak[4], failPhase, failCode, failMs;
static void phaseEnd(unsigned phase, uint32_t start)
{
    const uint32_t elapsed = DWT->CYCCNT - start;
    if (elapsed > phasePeak[phase]) phasePeak[phase] = elapsed;
}

void av_sd_timing(uint32_t *peaks, uint32_t *phase, uint32_t *code, uint32_t *ms)
{
    for (unsigned i = 0; i < 4; ++i) peaks[i] = phasePeak[i] / (SystemCoreClock / 1000000u);
    *phase = failPhase;
    *code = failCode;
    *ms = failMs;
}

static DRESULT sampleFailed(unsigned phase)
{
    failPhase = phase;
    failCode = hsd1.ErrorCode;
    failMs = HAL_GetTick();
    const uint32_t start = DWT->CYCCNT;
    const DRESULT result = transferFailed(&sampleErrors);
    phaseEnd(3, start);
    return result;
}

static int startSampleRead(DWORD sector, UINT sectors, uint32_t *submitted)
{
    const uint32_t saved = __get_BASEPRI();
    __set_BASEPRI_MAX(6U << (8U - __NVIC_PRIO_BITS));
    __DSB();
    __ISB();
    const int ok = BSP_SD_ReadBlocks_DMA((uint32_t *)aspSector, sector, sectors) == MSD_OK;
    *submitted = DWT->CYCCNT;
    __set_BASEPRI(saved);
    __ISB();
    return ok;
}
#endif

static DRESULT sampleRead(BYTE *buff, DWORD sector, UINT count)
{
    while (count) {
        const UINT sectors = count > ASP_SD_SECTORS ? ASP_SD_SECTORS : count;
        const unsigned length = sectors * SD_DEFAULT_BLOCK_SIZE;
        const uint32_t started = HAL_GetTick();
        const uint32_t cycles = DWT->CYCCNT;
        aspReadDone = 0;
        /* Dedicated DMA memory, whole cache lines, outside DTCM. */
        SCB_InvalidateDCache_by_Addr((uint32_t *)aspSector, length);
#ifdef FREAKIT_SAFE5
        uint32_t waitStart;
        const int launched = startSampleRead(sector, sectors, &waitStart);
        if (waitStart - cycles > phasePeak[0]) phasePeak[0] = waitStart - cycles;
        if (!launched) return sampleFailed(1);
#else
        if (BSP_SD_ReadBlocks_DMA((uint32_t *)aspSector, sector, sectors) != MSD_OK)
            return transferFailed(&sampleErrors);
#endif
        while (!aspReadDone && HAL_GetTick() - started < ASP_TIMEOUT) {
            av_sample_sd_service_audio();
            if (hsd1.State == HAL_SD_STATE_READY && hsd1.ErrorCode != HAL_SD_ERROR_NONE) break;
        }
        endDataIrq();
#ifdef FREAKIT_SAFE5
        phaseEnd(1, waitStart);
        const int received = aspReadDone && hsd1.ErrorCode == HAL_SD_ERROR_NONE;
        const uint32_t readyStart = DWT->CYCCNT;
        const int ok = received && cardReady(started, ASP_TIMEOUT, 1);
        if (received) phaseEnd(2, readyStart);
#else
        const int ok = aspReadDone && hsd1.ErrorCode == HAL_SD_ERROR_NONE &&
                       cardReady(started, ASP_TIMEOUT, 1);
#endif
        const uint32_t elapsed = DWT->CYCCNT - cycles;
        if (elapsed > aspWorstCycles) aspWorstCycles = elapsed;
#ifdef FREAKIT_SAFE5
        if (!ok) return sampleFailed(received ? 3 : 2);
#else
        if (!ok) return transferFailed(&sampleErrors);
#endif
        SCB_InvalidateDCache_by_Addr((uint32_t *)aspSector, length);
        memcpy(buff, aspSector, length);
        buff += length;
        sector += sectors;
        count -= sectors;
    }
    return RES_OK;
}

DRESULT SD_read(BYTE lun, BYTE *buff, DWORD sector, UINT count)
{
  if (av_sample_sd_reading) return sampleRead(buff, sector, count);
  endDataIrq();
  if (BSP_SD_ReadBlocks((uint32_t *)buff, sector, count, SD_TIMEOUT) != MSD_OK ||
      !cardReady(HAL_GetTick(), SD_TIMEOUT, 0))
      return transferFailed(&diskErrors);
  return RES_OK;
}

/* USER CODE BEGIN beforeWriteSection */
/* can be used to modify previous code / undefine following code / add new code */
/* USER CODE END beforeWriteSection */
/**
  * @brief  Writes Sector(s)
  * @param  lun : not used
  * @param  *buff: Data to be written
  * @param  sector: Sector address (LBA)
  * @param  count: Number of sectors to write (1..128)
  * @retval DRESULT: Operation result
  */
#if _USE_WRITE == 1

DRESULT SD_write(BYTE lun, const BYTE *buff, DWORD sector, UINT count)
{
  endDataIrq();
  if (BSP_SD_WriteBlocks((uint32_t *)buff, sector, count, SD_TIMEOUT) != MSD_OK ||
      !cardReady(HAL_GetTick(), SD_TIMEOUT, 0))
      return transferFailed(&diskErrors);
  return RES_OK;
}
#endif /* _USE_WRITE == 1 */

/* USER CODE BEGIN beforeIoctlSection */
/* can be used to modify previous code / undefine following code / add new code */
/* USER CODE END beforeIoctlSection */
/**
  * @brief  I/O control operation
  * @param  lun : not used
  * @param  cmd: Control code
  * @param  *buff: Buffer to send/receive control data
  * @retval DRESULT: Operation result
  */
#if _USE_IOCTL == 1
DRESULT SD_ioctl(BYTE lun, BYTE cmd, void *buff)
{
  DRESULT res = RES_ERROR;
  BSP_SD_CardInfo CardInfo;

  if (Stat & STA_NOINIT) return RES_NOTRDY;

  switch (cmd)
  {
  /* Make sure that no pending write process */
  case CTRL_SYNC :
    res = RES_OK;
    break;

  /* Get number of sectors on the disk (DWORD) */
  case GET_SECTOR_COUNT :
    BSP_SD_GetCardInfo(&CardInfo);
    *(DWORD*)buff = CardInfo.LogBlockNbr;
    res = RES_OK;
    break;

  /* Get R/W sector size (WORD) */
  case GET_SECTOR_SIZE :
    BSP_SD_GetCardInfo(&CardInfo);
    *(WORD*)buff = CardInfo.LogBlockSize;
    res = RES_OK;
    break;

  /* Get erase block size in unit of sector (DWORD) */
  case GET_BLOCK_SIZE :
    BSP_SD_GetCardInfo(&CardInfo);
    *(DWORD*)buff = CardInfo.LogBlockSize / SD_DEFAULT_BLOCK_SIZE;
    res = RES_OK;
    break;

  default:
    res = RES_PARERR;
  }

  return res;
}
#endif /* _USE_IOCTL == 1 */

/* USER CODE BEGIN afterIoctlSection */
/* can be used to modify previous code / undefine following code / add new code */
/* USER CODE END afterIoctlSection */

/* USER CODE BEGIN lastSection */
/* can be used to modify / undefine previous code or add new code */
/* USER CODE END lastSection */
