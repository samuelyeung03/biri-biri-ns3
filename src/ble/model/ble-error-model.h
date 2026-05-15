/* -*-  Mode: C++; c-file-style: "gnu"; indent-tabs-mode:nil; -*- */
/*
 * Copyright (c) 2011 The Boeing Company
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation;
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 *
 * Author: Gary Pei <guangyu.pei@boeing.com>
 */
#ifndef BLE_ERROR_MODEL_H
#define BLE_ERROR_MODEL_H


#include <ns3/object.h>

namespace ns3 {

// Forward declaration — PhyMode is defined in ble-phy.h but we avoid a
// circular include by forward-declaring the enum here.
class BlePhy;

/**
 * \ingroup BLE
 *
 * GFSK BER model for BLE (BT=0.5, h=0.5).
 * Supports all four BLE PHY modes including LE Coded with FEC gain.
 */
class BleErrorModel : public Object
{
public:
  static TypeId GetTypeId (void);

  BleErrorModel (void);

  /**
   * Return BER for given SNR and PHY mode.
   *
   * \param snr  SNR as a power ratio (not dB)
   * \param mode BLE PHY mode (affects FEC coding gain for Coded PHY)
   * \return bit error rate
   */
  long double GetBER (double snr, int phyMode = 0) const;

private:

};


} // namespace ns3

#endif /* BLE_ERROR_MODEL_H */


