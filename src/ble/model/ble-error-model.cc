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
#include "ble-error-model.h"
#include <ns3/log.h>

#define _USE_MATH_DEFINES
#include <cmath>

namespace ns3 {

NS_LOG_COMPONENT_DEFINE("BleErrorModel");
NS_OBJECT_ENSURE_REGISTERED (BleErrorModel);

TypeId
BleErrorModel::GetTypeId (void)
{
	static TypeId tid = TypeId ("ns3::BleErrorModel")
		.SetParent<Object> ()
		.AddConstructor<BleErrorModel> ()
	;
	return tid;
}

BleErrorModel::BleErrorModel (void)
{

}

long double
BleErrorModel::GetBER (double snr, int phyMode) const
{
  if (snr <= 0) return 0.5L;
  // GFSK BER approximation (BT=0.5, h=0.5).
  // Coded PHY modes get FEC coding gain: S=8 → 4×, S=2 → 2×.
  double scale = 0.68;
  if (phyMode == 2) scale = 2.72;  // PHY_CODED_S8
  if (phyMode == 3) scale = 1.36;  // PHY_CODED_S2
  return 0.5L * erfcl (sqrtl (scale * (long double)snr));
}

} // namespace ns3
