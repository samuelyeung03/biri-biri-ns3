/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * BLE HCI test suite — exercises the HCI layer using real HCI commands
 * instead of the direct CreateLink/SendFrom API.
 *
 * Test cases:
 *   BleHciTestCase1 — advertising + scanning + connection setup
 *   BleHciTestCase2 — connection + ACL data transfer
 *   BleHciTestCase3 — disconnect via HCI
 *   BleHciTestCase4 — PHY update
 *   BleHciTestCase5 — unimplemented command returns error
 */
#include <ns3/log.h>
#include <ns3/core-module.h>
#include <ns3/ble-module.h>
#include <ns3/propagation-loss-model.h>
#include <ns3/propagation-delay-model.h>
#include <ns3/simulator.h>
#include <ns3/single-model-spectrum-channel.h>
#include <ns3/packet.h>
#include <ns3/mobility-module.h>
#include <ns3/test.h>
#include <vector>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE ("BleHciTestSuite");

// ── Shared setup helper ───────────────────────────────────────────────────

static void
SetupTwoNodes (NodeContainer& nodes,
               NetDeviceContainer& devs,
               std::vector<Ptr<BleHciHost>>& hosts)
{
  nodes.Create (2);

  MobilityHelper mob;
  mob.SetMobilityModel ("ns3::ConstantPositionMobilityModel");
  mob.Install (nodes);
  nodes.Get (0)->GetObject<MobilityModel> ()->SetPosition (Vector (0, 0, 0));
  nodes.Get (1)->GetObject<MobilityModel> ()->SetPosition (Vector (5, 0, 0));

  Ptr<SingleModelSpectrumChannel> ch = CreateObject<SingleModelSpectrumChannel> ();
  ch->AddPropagationLossModel (CreateObject<LogDistancePropagationLossModel> ());
  ch->SetPropagationDelayModel (
      CreateObject<ConstantSpeedPropagationDelayModel> ());

  BleHelper bleHelper;
  bleHelper.SetChannel (ch);
  devs = bleHelper.Install (nodes);

  DynamicCast<BleNetDevice> (devs.Get (0))->SetAddress (Mac16Address ("00:01"));
  DynamicCast<BleNetDevice> (devs.Get (1))->SetAddress (Mac16Address ("00:02"));

  hosts = BleHciHelper::Install (devs);
}

// ── Test case 1: advertising → scanning → connection ─────────────────────

class BleHciTestCase1 : public TestCase
{
public:
  BleHciTestCase1 ()
    : TestCase ("HCI: advertising + scanning + LE_Create_Connection") {}

private:
  void DoRun () override
  {
    NodeContainer nodes;
    NetDeviceContainer devs;
    std::vector<Ptr<BleHciHost>> hosts;
    SetupTwoNodes (nodes, devs, hosts);

    Ptr<BleHciHost> master = hosts[0]; // initiator
    Ptr<BleHciHost> slave  = hosts[1]; // advertiser

    // ── Slave: set advertising parameters and enable ──────────────────
    HciLeSetAdvParamsParams advParams{};
    advParams.advIntervalMin  = 0x0020; // 20 ms
    advParams.advIntervalMax  = 0x0020;
    advParams.advType         = HCI_ADV_TYPE_IND;
    advParams.ownAddressType  = HCI_ADDR_TYPE_PUBLIC;
    advParams.advChannelMap   = 0x07;
    slave->LeSetAdvertisingParameters (advParams);
    slave->LeSetAdvertisingEnable (true);

    // ── Master: enable scanning — should immediately get a report ─────
    bool reportReceived = false;
    master->SetAdvertisingReportCallback (
        [&] (const HciLeAdvertisingReportParams& r) {
          reportReceived = true;
        });
    master->LeSetScanEnable (true);

    NS_TEST_ASSERT_MSG_EQ (reportReceived, true,
        "Master did not receive LE_Advertising_Report");

    // ── Master: create connection ─────────────────────────────────────
    bool masterConnected = false;
    uint16_t masterHandle = HCI_HANDLE_INVALID;
    master->SetConnectionCompleteCallback (
        [&] (const HciLeConnectionCompleteParams& e) {
          masterConnected = (e.status == HCI_SUCCESS);
          masterHandle    = e.connectionHandle;
        });

    bool slaveConnected = false;
    uint16_t slaveHandle = HCI_HANDLE_INVALID;
    slave->SetConnectionCompleteCallback (
        [&] (const HciLeConnectionCompleteParams& e) {
          slaveConnected = (e.status == HCI_SUCCESS);
          slaveHandle    = e.connectionHandle;
        });

    HciLeCreateConnParams connParams{};
    connParams.peerAddressType  = HCI_ADDR_TYPE_PUBLIC;
    connParams.peerAddress[0]   = 0x00;
    connParams.peerAddress[1]   = 0x02; // "00:02"
    connParams.connIntervalMin  = 6;    // 7.5 ms
    connParams.connIntervalMax  = 6;
    connParams.supervisionTimeout = 100; // 1 s
    master->LeCreateConnection (connParams);

    Simulator::Stop (MilliSeconds (50));
    Simulator::Run ();

    NS_TEST_ASSERT_MSG_EQ (masterConnected, true,
        "Master did not receive Connection_Complete");
    NS_TEST_ASSERT_MSG_NE (masterHandle, HCI_HANDLE_INVALID,
        "Master connection handle is invalid");
    NS_TEST_ASSERT_MSG_EQ (slaveConnected, true,
        "Slave did not receive Connection_Complete");
    NS_TEST_ASSERT_MSG_NE (slaveHandle, HCI_HANDLE_INVALID,
        "Slave connection handle is invalid");

    Simulator::Destroy ();
    BleAdvertisingManager::GetInstance ().Reset ();
  }
};

// ── Test case 2: ACL data transfer ───────────────────────────────────────

class BleHciTestCase2 : public TestCase
{
public:
  BleHciTestCase2 ()
    : TestCase ("HCI: ACL data transfer after connection") {}

private:
  void DoRun () override
  {
    NodeContainer nodes;
    NetDeviceContainer devs;
    std::vector<Ptr<BleHciHost>> hosts;
    SetupTwoNodes (nodes, devs, hosts);

    Ptr<BleHciHost> master = hosts[0];
    Ptr<BleHciHost> slave  = hosts[1];

    // Connect
    HciLeSetAdvParamsParams advParams{};
    advParams.advType        = HCI_ADV_TYPE_IND;
    advParams.advChannelMap  = 0x07;
    slave->LeSetAdvertisingParameters (advParams);
    slave->LeSetAdvertisingEnable (true);
    master->LeSetScanEnable (true);

    uint16_t masterHandle = HCI_HANDLE_INVALID;
    master->SetConnectionCompleteCallback (
        [&] (const HciLeConnectionCompleteParams& e) {
          if (e.status == HCI_SUCCESS) masterHandle = e.connectionHandle;
        });

    HciLeCreateConnParams connParams{};
    connParams.peerAddress[0]  = 0x00;
    connParams.peerAddress[1]  = 0x02;
    connParams.connIntervalMin = 6;
    connParams.connIntervalMax = 6;
    connParams.supervisionTimeout = 100;
    master->LeCreateConnection (connParams);

    // Wait for connection, then send data
    uint32_t rxCount = 0;
    slave->SetAclDataCallback (
        [&] (uint16_t /*handle*/, Ptr<Packet> /*pkt*/) { rxCount++; });

    Simulator::Schedule (MilliSeconds (5), [&] () {
      if (masterHandle != HCI_HANDLE_INVALID)
        master->SendAclData (masterHandle, Create<Packet> (20));
    });
    Simulator::Schedule (MilliSeconds (10), [&] () {
      if (masterHandle != HCI_HANDLE_INVALID)
        master->SendAclData (masterHandle, Create<Packet> (20));
    });

    Simulator::Stop (MilliSeconds (100));
    Simulator::Run ();

    NS_TEST_ASSERT_MSG_NE (masterHandle, HCI_HANDLE_INVALID,
        "Connection was not established");
    NS_TEST_ASSERT_MSG_GT (rxCount, 0u,
        "Slave received no ACL data packets");

    Simulator::Destroy ();
    BleAdvertisingManager::GetInstance ().Reset ();
  }
};

// ── Test case 3: disconnect via HCI ──────────────────────────────────────

class BleHciTestCase3 : public TestCase
{
public:
  BleHciTestCase3 ()
    : TestCase ("HCI: disconnect via HCI_Disconnect") {}

private:
  void DoRun () override
  {
    NodeContainer nodes;
    NetDeviceContainer devs;
    std::vector<Ptr<BleHciHost>> hosts;
    SetupTwoNodes (nodes, devs, hosts);

    Ptr<BleHciHost> master = hosts[0];
    Ptr<BleHciHost> slave  = hosts[1];

    HciLeSetAdvParamsParams advParams{};
    advParams.advType       = HCI_ADV_TYPE_IND;
    advParams.advChannelMap = 0x07;
    slave->LeSetAdvertisingParameters (advParams);
    slave->LeSetAdvertisingEnable (true);
    master->LeSetScanEnable (true);

    uint16_t masterHandle = HCI_HANDLE_INVALID;
    master->SetConnectionCompleteCallback (
        [&] (const HciLeConnectionCompleteParams& e) {
          if (e.status == HCI_SUCCESS) masterHandle = e.connectionHandle;
        });

    HciLeCreateConnParams connParams{};
    connParams.peerAddress[0]  = 0x00;
    connParams.peerAddress[1]  = 0x02;
    connParams.connIntervalMin = 6;
    connParams.connIntervalMax = 6;
    connParams.supervisionTimeout = 100;
    master->LeCreateConnection (connParams);

    bool disconnected = false;
    master->SetDisconnectionCompleteCallback (
        [&] (const HciDisconnectionCompleteParams& e) {
          disconnected = (e.status == HCI_SUCCESS);
        });

    Simulator::Schedule (MilliSeconds (10), [&] () {
      if (masterHandle != HCI_HANDLE_INVALID)
        master->Disconnect (masterHandle, HCI_ERROR_REMOTE_USER_TERM);
    });

    Simulator::Stop (MilliSeconds (50));
    Simulator::Run ();

    NS_TEST_ASSERT_MSG_NE (masterHandle, HCI_HANDLE_INVALID,
        "Connection was not established");
    NS_TEST_ASSERT_MSG_EQ (disconnected, true,
        "Disconnection_Complete event not received");

    Simulator::Destroy ();
    BleAdvertisingManager::GetInstance ().Reset ();
  }
};

// ── Test case 4: PHY update ───────────────────────────────────────────────

class BleHciTestCase4 : public TestCase
{
public:
  BleHciTestCase4 ()
    : TestCase ("HCI: LE_Set_PHY update to 2M") {}

private:
  void DoRun () override
  {
    NodeContainer nodes;
    NetDeviceContainer devs;
    std::vector<Ptr<BleHciHost>> hosts;
    SetupTwoNodes (nodes, devs, hosts);

    Ptr<BleHciHost> master = hosts[0];
    Ptr<BleHciHost> slave  = hosts[1];

    HciLeSetAdvParamsParams advParams{};
    advParams.advType       = HCI_ADV_TYPE_IND;
    advParams.advChannelMap = 0x07;
    slave->LeSetAdvertisingParameters (advParams);
    slave->LeSetAdvertisingEnable (true);
    master->LeSetScanEnable (true);

    uint16_t masterHandle = HCI_HANDLE_INVALID;
    master->SetConnectionCompleteCallback (
        [&] (const HciLeConnectionCompleteParams& e) {
          if (e.status == HCI_SUCCESS) masterHandle = e.connectionHandle;
        });

    HciLeCreateConnParams connParams{};
    connParams.peerAddress[0]  = 0x00;
    connParams.peerAddress[1]  = 0x02;
    connParams.connIntervalMin = 6;
    connParams.connIntervalMax = 6;
    connParams.supervisionTimeout = 100;
    master->LeCreateConnection (connParams);

    bool phyUpdated = false;
    uint8_t newTxPhy = 0;
    master->SetPhyUpdateCompleteCallback (
        [&] (const HciLePhyUpdateCompleteParams& e) {
          phyUpdated = (e.status == HCI_SUCCESS);
          newTxPhy   = e.txPhy;
        });

    Simulator::Schedule (MilliSeconds (5), [&] () {
      if (masterHandle != HCI_HANDLE_INVALID)
        master->LeSetPhy (masterHandle, HCI_PHY_NO_PREF,
                          HCI_PHY_2M, HCI_PHY_2M);
    });

    Simulator::Stop (MilliSeconds (50));
    Simulator::Run ();

    NS_TEST_ASSERT_MSG_NE (masterHandle, HCI_HANDLE_INVALID,
        "Connection was not established");
    NS_TEST_ASSERT_MSG_EQ (phyUpdated, true,
        "PHY_Update_Complete event not received");
    NS_TEST_ASSERT_MSG_EQ (newTxPhy, HCI_PHY_2M,
        "TX PHY was not updated to 2M");

    Simulator::Destroy ();
    BleAdvertisingManager::GetInstance ().Reset ();
  }
};

// ── Test case 5: unimplemented command returns error ──────────────────────

class BleHciTestCase5 : public TestCase
{
public:
  BleHciTestCase5 ()
    : TestCase ("HCI: unimplemented command returns HCI_ERROR_UNKNOWN_HCI_COMMAND") {}

private:
  void DoRun () override
  {
    NodeContainer nodes;
    NetDeviceContainer devs;
    std::vector<Ptr<BleHciHost>> hosts;
    SetupTwoNodes (nodes, devs, hosts);

    Ptr<BleHciHost> host = hosts[0];

    uint16_t receivedOpcode = 0;
    uint8_t  receivedStatus = 0xFF;
    host->SetCommandCompleteCallback (
        [&] (uint16_t opcode, uint8_t status) {
          receivedOpcode = opcode;
          receivedStatus = status;
        });

    // LE_Encrypt (0x2017) is defined but not implemented.
    host->GetController ()->SendCommand (HCI_OP_LE_ENCRYPT, nullptr, 0);

    NS_TEST_ASSERT_MSG_EQ (receivedOpcode, HCI_OP_LE_ENCRYPT,
        "Command_Complete opcode mismatch");
    NS_TEST_ASSERT_MSG_EQ (receivedStatus, HCI_ERROR_UNKNOWN_HCI_COMMAND,
        "Expected HCI_ERROR_UNKNOWN_HCI_COMMAND for unimplemented command");

    Simulator::Destroy ();
    BleAdvertisingManager::GetInstance ().Reset ();
  }
};

// ── Test suite registration ───────────────────────────────────────────────

class BleHciTestSuite : public TestSuite
{
public:
  BleHciTestSuite ()
    : TestSuite ("ble-hci", Type::UNIT)
  {
    AddTestCase (new BleHciTestCase1, TestCase::Duration::QUICK);
    AddTestCase (new BleHciTestCase2, TestCase::Duration::QUICK);
    AddTestCase (new BleHciTestCase3, TestCase::Duration::QUICK);
    AddTestCase (new BleHciTestCase4, TestCase::Duration::QUICK);
    AddTestCase (new BleHciTestCase5, TestCase::Duration::QUICK);
  }
};

static BleHciTestSuite bleHciTestSuite;
